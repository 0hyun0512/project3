#include <STM32FreeRTOS.h>
#include <SPI.h>
#include <event_groups.h>
#include <queue.h>
#include <semphr.h>
#include <timers.h>
#include "../common/radio.h"

HardwareSerial wand(PA10, PA9); // USART1 RX, TX
constexpr int ce = PB0;
constexpr int csn = PB1;
constexpr unsigned adcLength = SAMPLE_COUNT;
constexpr unsigned adcEnergyThreshold = 120; // ADC RMS counts; calibrate in place.
ADC_HandleTypeDef adc;
DMA_HandleTypeDef dma;
TIM_HandleTypeDef trigger;
uint16_t adcValues[adcLength];
TaskHandle_t sampler;
QueueHandle_t commands, results;
SemaphoreHandle_t spiMutex, buffers;
EventGroupHandle_t events;
TimerHandle_t deadline;
bool adcReady;

static void radio_transfer(uint8_t *data, unsigned size) {
  xSemaphoreTake(spiMutex, portMAX_DELAY);
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(csn, LOW);
  for (unsigned i = 0; i < size; ++i) data[i] = SPI.transfer(data[i]);
  digitalWrite(csn, HIGH);
  SPI.endTransaction();
  xSemaphoreGive(spiMutex);
}
static void radio_ce(int enabled) { digitalWrite(ce, enabled); }
static void radio_wait_ms(unsigned ms) { vTaskDelay(pdMS_TO_TICKS(ms) + 1); }

extern "C" void DMA1_Channel1_IRQHandler() { HAL_DMA_IRQHandler(&dma); }
extern "C" void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *handle) {
  if (handle != &adc) return;
  BaseType_t wake = pdFALSE;
  vTaskNotifyGiveFromISR(sampler, &wake);
  portYIELD_FROM_ISR(wake);
}

bool configureAdc() {
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_ADC1_CLK_ENABLE();
  __HAL_RCC_DMA1_CLK_ENABLE();
  __HAL_RCC_TIM3_CLK_ENABLE();
  __HAL_RCC_ADC_CONFIG(RCC_ADCPCLK2_DIV6);
  GPIO_InitTypeDef input = {};
  input.Pin = GPIO_PIN_0;
  input.Mode = GPIO_MODE_ANALOG;
  HAL_GPIO_Init(GPIOA, &input);
  dma.Instance = DMA1_Channel1;
  dma.Init.Direction = DMA_PERIPH_TO_MEMORY;
  dma.Init.PeriphInc = DMA_PINC_DISABLE;
  dma.Init.MemInc = DMA_MINC_ENABLE;
  dma.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
  dma.Init.MemDataAlignment = DMA_MDATAALIGN_HALFWORD;
  dma.Init.Mode = DMA_NORMAL;
  dma.Init.Priority = DMA_PRIORITY_HIGH;
  if (HAL_DMA_Init(&dma) != HAL_OK) return false;
  adc.Instance = ADC1;
  adc.Init.ScanConvMode = ADC_SCAN_DISABLE;
  adc.Init.ContinuousConvMode = DISABLE;
  adc.Init.DiscontinuousConvMode = DISABLE;
  adc.Init.ExternalTrigConv = ADC_EXTERNALTRIGCONV_T3_TRGO;
  adc.Init.DataAlign = ADC_DATAALIGN_RIGHT;
  adc.Init.NbrOfConversion = 1;
  __HAL_LINKDMA(&adc, DMA_Handle, dma);
  HAL_NVIC_SetPriority(DMA1_Channel1_IRQn, configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY, 0);
  HAL_NVIC_EnableIRQ(DMA1_Channel1_IRQn);
  ADC_ChannelConfTypeDef channel = {};
  channel.Channel = ADC_CHANNEL_0;
  channel.Rank = ADC_REGULAR_RANK_1;
  channel.SamplingTime = ADC_SAMPLETIME_55CYCLES_5;
  TIM_MasterConfigTypeDef master = {};
  master.MasterOutputTrigger = TIM_TRGO_UPDATE;
  trigger.Instance = TIM3;
  const uint32_t apb1 = HAL_RCC_GetPCLK1Freq();
  const uint32_t timerClock = (RCC->CFGR & RCC_CFGR_PPRE1) ? 2 * apb1 : apb1;
  trigger.Init.Prescaler = timerClock / 1000000 - 1;
  trigger.Init.Period = 124; // 8 kHz
  trigger.Init.CounterMode = TIM_COUNTERMODE_UP;
  return HAL_ADC_Init(&adc) == HAL_OK && HAL_ADC_ConfigChannel(&adc, &channel) == HAL_OK
      && HAL_ADCEx_Calibration_Start(&adc) == HAL_OK && HAL_TIM_Base_Init(&trigger) == HAL_OK
      && HAL_TIMEx_MasterConfigSynchronization(&trigger, &master) == HAL_OK;
}

void expire(TimerHandle_t) { xEventGroupSetBits(events, 4); }

void measureMetal(RadioPacket &result) {
  while (wand.available()) wand.read();
  wand.write('M');
  const TickType_t start = xTaskGetTickCount();
  while (xTaskGetTickCount() - start < pdMS_TO_TICKS(340)) {
    const int response = wand.read();
    if (response == '0' || response == '1') {
      result.flags = VALID | (response == '1' ? HIT : 0);
      return;
    }
    vTaskDelay(1);
  }
}

void measureCoil(RadioPacket &result) {
  if (!adcReady) return;
  // Also covers the Uno's normal pulse if its reply was lost.
  vTaskDelay(pdMS_TO_TICKS(35) + 1);
  ulTaskNotifyTake(pdTRUE, 0);
  if (HAL_ADC_Start_DMA(&adc, reinterpret_cast<uint32_t *>(adcValues), adcLength) != HAL_OK) return;
  __HAL_TIM_SET_COUNTER(&trigger, 0);
  const bool ready = HAL_TIM_Base_Start(&trigger) == HAL_OK &&
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(30) + 1);
  HAL_TIM_Base_Stop(&trigger);
  HAL_ADC_Stop_DMA(&adc);
  if (!ready) return;
  int32_t sum = 0, squares = 0;
  for (unsigned i = 0; i < adcLength; ++i) {
    if (adcValues[i] <= 4 || adcValues[i] >= 4091) return;
    const int16_t value = adcValues[i] - 2048;
    result.samples[i] = value;
    sum += value;
    squares += value * value;
  }
  const int32_t mean = sum / int(adcLength);
  const unsigned variance = squares / adcLength - mean * mean;
  result.flags = VALID | (variance >= adcEnergyThreshold * adcEnergyThreshold ? HIT : 0);
}

void sampleTask(void *) {
  RadioPacket result = {};
  for (;;) {
    xQueueReceive(commands, &result, portMAX_DELAY);
    uint8_t metalCount = result.metal_count;
    uint8_t coilCount = result.coil_count;
    xEventGroupClearBits(events, 3);
    const uint8_t previousFailure = result.flags;
    result.type = RADIO_RESULT;
    result.flags = 0;
    // Select the most deficient local sensor, constrained by the central grant.
    if (result.mode == pick_sensor(metalCount, coilCount, previousFailure)) {
      if (result.mode == METAL) measureMetal(result);
      if (result.mode == COIL) measureCoil(result);
    }
    if ((xEventGroupGetBits(events) & 4) != 0) result.flags = 0;
    if (result.flags & VALID) {
      if (result.mode == METAL) ++metalCount;
      if (result.mode == COIL) ++coilCount;
      if (metalCount >= SAMPLE_TARGET) xEventGroupSetBits(events, 1);
      if (coilCount >= SAMPLE_TARGET) xEventGroupSetBits(events, 2);
    }
    result.metal_count = metalCount;
    result.coil_count = coilCount;
    xQueueSend(results, &result, portMAX_DELAY);
  }
}

void radioTask(void *) {
  RadioPacket request = {}, reply = {};
  if (!radio_init()) vTaskDelete(nullptr);
  radio_listen();
  for (;;) {
    if (!radio_receive(&request) || request.type != RADIO_POLL ||
        (request.mode != METAL && request.mode != COIL)) {
      vTaskDelay(1);
      continue;
    }
    radio_ce(0);
    if (xSemaphoreTake(buffers, 0) == pdPASS) {
      xEventGroupClearBits(events, 4);
      xTimerReset(deadline, portMAX_DELAY);
      xQueueSend(commands, &request, portMAX_DELAY);
      xQueueReceive(results, &reply, portMAX_DELAY);
      xTimerStop(deadline, portMAX_DELAY);
      xSemaphoreGive(buffers);
      radio_wait_ms(4);
      radio_send(&reply);
    }
    radio_listen();
  }
}

void setup() {
  pinMode(ce, OUTPUT);
  digitalWrite(ce, LOW);
  pinMode(csn, OUTPUT);
  digitalWrite(csn, HIGH);
  SPI.setSCLK(PA5);
  SPI.setMISO(PA6);
  SPI.setMOSI(PA7);
  SPI.begin();
  wand.begin(9600);
  adcReady = configureAdc();
  commands = xQueueCreate(1, sizeof(RadioPacket));
  results = xQueueCreate(1, sizeof(RadioPacket));
  spiMutex = xSemaphoreCreateMutex();
  buffers = xSemaphoreCreateCounting(1, 1);
  events = xEventGroupCreate();
  deadline = xTimerCreate("MagLease", pdMS_TO_TICKS(425), pdFALSE, nullptr, expire);
  if (!commands || !results || !spiMutex || !buffers || !events || !deadline) return;
  if (xTaskCreate(sampleTask, "Magnetic", 384, nullptr, 3, &sampler) != pdPASS) return;
  if (xTaskCreate(radioTask, "Radio", 384, nullptr, 2, nullptr) != pdPASS) return;
  vTaskStartScheduler();
}
void loop() {}
