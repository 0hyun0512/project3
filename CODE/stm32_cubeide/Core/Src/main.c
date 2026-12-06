/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

#include "main.h"

/* USER CODE BEGIN Includes */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "radio.h"
/* USER CODE END Includes */

/* USER CODE BEGIN PTD */
/* USER CODE END PTD */

/* USER CODE BEGIN PD */
/* USER CODE END PD */

/* USER CODE BEGIN PM */
/* USER CODE END PM */

ADC_HandleTypeDef hadc1;
SPI_HandleTypeDef hspi1;
UART_HandleTypeDef huart1;
UART_HandleTypeDef huart2;

/* USER CODE BEGIN PV */
/* USER CODE END PV */

void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_USART2_UART_Init(void);
static void MX_ADC1_Init(void);
static void MX_SPI1_Init(void);
static void MX_USART1_UART_Init(void);

/* USER CODE BEGIN PFP */
/* USER CODE END PFP */

/* USER CODE BEGIN 0 */

/* ===== Debug switches. Output: USART2 = ST-Link virtual COM port, 115200 8N1. ===== */
#define NRF_DEBUG             1      /* 0: keep only the original one-line poll log            */
#define NRF_AUTO_RECOVER      1      /* 0: never re-initialise the nRF on its own                */
#define NRF_SILENCE_MS        1500u  /* no Zybo poll for this long = "silent" (Zybo polls 1/s)   */
#define NRF_IDLE_REPORT_MS    1000u  /* while silent, print the nRF state this often            */
#define NRF_CHECK_MS          3000u  /* while silent, compare registers with radio_init() values */
#define NRF_FORCE_REINIT_MS   10000u /* while silent this long, re-init even if registers look OK */
#define NRF_STATS_MS          10000u /* summary line period                                       */

static uint32_t spi_errors; /* HAL SPI calls that failed (data replaced by 0xFF) */

/* nRF24L01 SPI1 adapter. CSN stays low throughout each transfer. */
static void radio_transfer(uint8_t *data, unsigned size)
{
  uint8_t rx[1 + sizeof(RadioPacket)];

  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_1, GPIO_PIN_RESET);
  HAL_StatusTypeDef status =
      HAL_SPI_TransmitReceive(&hspi1, data, rx, (uint16_t)size, 10);
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_1, GPIO_PIN_SET);
  if (status != HAL_OK)
  {
    ++spi_errors;
  }

  for (unsigned i = 0; i < size; ++i)
  {
    data[i] = status == HAL_OK ? rx[i] : 0xff;
  }
}

static void radio_ce(int enabled)
{
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_0,
                    enabled ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static void radio_wait_ms(unsigned ms)
{
  HAL_Delay(ms);
}

static void console(const char *text)
{
  HAL_UART_Transmit(&huart2, (uint8_t *)text, (uint16_t)strlen(text), 100);
}

/* Every debug line starts with the STM32 uptime in ms so it can be lined up with the Zybo log. */
static void consolef(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void consolef(const char *format, ...)
{
  char line[200];
  int used = snprintf(line, sizeof line, "%7lu ", (unsigned long)HAL_GetTick());
  va_list args;
  va_start(args, format);
  vsnprintf(line + used, sizeof line - (size_t)used, format, args);
  va_end(args);
  console(line);
}

typedef struct
{
  uint8_t config, en_aa, en_rxaddr, setup_retr, rf_ch, rf_setup;
  uint8_t status, observe_tx, rpd, fifo, rx_pw;
  uint8_t addr[5];
} NrfRegs;

static void nrf_read_regs(NrfRegs *r)
{
  uint8_t addr[6] = { 0x0a, 0xff, 0xff, 0xff, 0xff, 0xff }; /* R_REGISTER RX_ADDR_P0 */
  radio_transfer(addr, sizeof addr);
  memcpy(r->addr, addr + 1, sizeof r->addr);
  r->config = (uint8_t)radio_read(0x00);
  r->en_aa = (uint8_t)radio_read(0x01);
  r->en_rxaddr = (uint8_t)radio_read(0x02);
  r->setup_retr = (uint8_t)radio_read(0x04);
  r->rf_ch = (uint8_t)radio_read(0x05);
  r->rf_setup = (uint8_t)radio_read(0x06);
  r->status = (uint8_t)radio_read(0x07);
  r->observe_tx = (uint8_t)radio_read(0x08);
  r->rpd = (uint8_t)radio_read(0x09);
  r->fifo = (uint8_t)radio_read(0x17);
  r->rx_pw = (uint8_t)radio_read(0x11);
}

/* Same values radio_init() writes. listening=1 also requires PRIM_RX (CONFIG bit 0). */
static int nrf_regs_ok(const NrfRegs *r, int listening)
{
  return r->rf_ch == 76 && r->rx_pw == sizeof(RadioPacket) && r->en_aa == 0x01 &&
         r->setup_retr == 0x3f && (r->config & 0x0a) == 0x0a &&
         (!listening || (r->config & 0x01)) && memcmp(r->addr, "EXAM3", 5) == 0;
}

static void nrf_print_regs(const char *why, const NrfRegs *r, int listening)
{
  consolef("[nRF %s] %s CONFIG=%02X EN_AA=%02X RXADDR=%02X RETR=%02X CH=%u RF=%02X "
           "STATUS=%02X OBS_TX=%02X RPD=%u FIFO=%02X PW=%u ADDR=%02X%02X%02X%02X%02X spi_err=%lu\r\n",
           why, nrf_regs_ok(r, listening) ? "OK" : "WRONG",
           r->config, r->en_aa, r->en_rxaddr, r->setup_retr, r->rf_ch, r->rf_setup,
           r->status, r->observe_tx, r->rpd & 1u, r->fifo, r->rx_pw,
           r->addr[0], r->addr[1], r->addr[2], r->addr[3], r->addr[4],
           (unsigned long)spi_errors);
}

static __attribute__((unused)) void print_reset_cause(void)
{
  const uint32_t csr = RCC->CSR;
  consolef("[reset] %s%s%s%s%s%s(RCC_CSR=%08lX)\r\n",
           (csr & RCC_CSR_PORRSTF) ? "power-on/brown-out " : "",
           (csr & RCC_CSR_PINRSTF) ? "NRST-pin/button " : "",
           (csr & RCC_CSR_SFTRSTF) ? "software " : "",
           (csr & RCC_CSR_IWDGRSTF) ? "independent-watchdog " : "",
           (csr & RCC_CSR_WWDGRSTF) ? "window-watchdog " : "",
           (csr & RCC_CSR_LPWRRSTF) ? "low-power " : "",
           (unsigned long)csr);
  RCC->CSR |= RCC_CSR_RMVF;
}

/* Counters for the periodic summary line. */
static struct
{
  uint32_t polls, ack_ok, ack_max_rt, ack_timeout, invalid, ignored;
  uint32_t uno_no_reply, mode_mismatch, recoveries;
} stats;

enum { UNO_OK, UNO_TX_FAIL, UNO_NO_REPLY, UNO_BAD_BYTE };

static int measure_metal(RadioPacket *reply, uint8_t *byte_out)
{
  uint8_t request = 'M';
  uint8_t response = 0;

  for (unsigned i = 0;
       i < 8 && HAL_UART_Receive(&huart1, &response, 1, 0) == HAL_OK;
       ++i)
  {
    /* Discard bytes left over from a previous measurement. */
  }

  if (HAL_UART_Transmit(&huart1, &request, 1, 20) != HAL_OK)
  {
    return UNO_TX_FAIL;
  }
  if (HAL_UART_Receive(&huart1, &response, 1, 340) != HAL_OK)
  {
    return UNO_NO_REPLY;
  }
  *byte_out = response;
  if (response == '0' || response == '1')
  {
    reply->flags = VALID | (response == '1' ? HIT : 0);
    return UNO_OK;
  }
  return UNO_BAD_BYTE;
}

/* Returns 0 on success, 1 ADC start failed, 2 conversion failed, 3 sample saturated (<=4 or >=4091). */
static int measure_coil(RadioPacket *reply, int32_t *variance_out, uint32_t *raw_out)
{
  /* Keep the settling delay used by the search-wand firmware. */
  HAL_Delay(35);

  const uint32_t cycles_per_sample = SystemCoreClock / 8000u;
  const uint32_t start = DWT->CYCCNT;
  int32_t sum = 0;
  int32_t squares = 0;

  for (unsigned i = 0; i < SAMPLE_COUNT; ++i)
  {
    const uint32_t wait_cycles = i * cycles_per_sample;

    while ((uint32_t)(DWT->CYCCNT - start) < wait_cycles)
    {
    }

    if (HAL_ADC_Start(&hadc1) != HAL_OK)
    {
      return 1;
    }

    HAL_StatusTypeDef status = HAL_ADC_PollForConversion(&hadc1, 2);
    uint32_t raw = status == HAL_OK ? HAL_ADC_GetValue(&hadc1) : 0;
    HAL_ADC_Stop(&hadc1);
    *raw_out = raw;

    if (status != HAL_OK)
    {
      return 2;
    }
    if (raw <= 4 || raw >= 4091)
    {
      return 3;
    }

    const int16_t sample = (int16_t)((int32_t)raw - 2048);
    reply->samples[i] = sample;
    sum += sample;
    squares += (int32_t)sample * sample;
  }

  const int32_t mean = sum / SAMPLE_COUNT;
  const int32_t variance = squares / SAMPLE_COUNT - mean * mean;
  *variance_out = variance;
  reply->flags = VALID | (variance >= 120 * 120 ? HIT : 0);
  return 0;
}

/* USER CODE END 0 */

int main(void)
{
  /* USER CODE BEGIN 1 */
  /* USER CODE END 1 */

  HAL_Init();

  /* USER CODE BEGIN Init */
  /* USER CODE END Init */

  SystemClock_Config();

  /* USER CODE BEGIN SysInit */
  /* USER CODE END SysInit */

  MX_GPIO_Init();
  MX_USART2_UART_Init();
  MX_ADC1_Init();
  MX_SPI1_Init();
  MX_USART1_UART_Init();

  /* USER CODE BEGIN 2 */
  const HAL_StatusTypeDef adc_cal = HAL_ADCEx_Calibration_Start(&hadc1);
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

  const uint32_t cycle_check = DWT->CYCCNT;
  HAL_Delay(1);
  const int adc_ready = adc_cal == HAL_OK && DWT->CYCCNT != cycle_check;

  console("CubeIDE wand ready\r\n");
#if NRF_DEBUG
  print_reset_cause();
#endif

  while (!radio_init())
  {
    console("nRF SPI FAIL: check power, SCK, MOSI, MISO and CSN\r\n");
    HAL_Delay(1000);
  }

  radio_listen();
  console("nRF SPI OK - waiting for Zybo poll\r\n");
#if NRF_DEBUG
  {
    NrfRegs regs;
    nrf_read_regs(&regs);
    nrf_print_regs("after init", &regs, 1);
  }
#endif

  if (!adc_ready)
  {
    console("PA0 ADC or sample timing unavailable\r\n");
  }
  /* USER CODE END 2 */

  /* USER CODE BEGIN WHILE */
  uint32_t last_poll_ms = HAL_GetTick();
  uint32_t last_report_ms = last_poll_ms;
  uint32_t last_check_ms = last_poll_ms;
  uint32_t last_reinit_ms = last_poll_ms;
  uint32_t last_stats_ms = last_poll_ms;
  uint32_t idle_polls = 0, idle_rpd = 0;
  /* Some of these are unused when NRF_DEBUG or NRF_AUTO_RECOVER is 0. */
  (void)last_report_ms; (void)last_check_ms; (void)last_reinit_ms; (void)last_stats_ms;
  (void)idle_polls; (void)idle_rpd;
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    RadioPacket request;
    memset(&request, 0, sizeof request);
    request.type = 0xff; /* sentinel: still 0xFF afterwards = RX FIFO was empty */

    const int good_magic = radio_receive(&request);
    if (!good_magic || request.type != RADIO_POLL ||
        (request.mode != METAL && request.mode != COIL))
    {
      const uint32_t now = HAL_GetTick();
#if NRF_DEBUG
      if (request.type != 0xff || request.magic != 0)
      {
        ++stats.ignored;
        consolef("[rx] ignored packet: magic=%02X type=%u mode=%u seq=%u\r\n",
                 request.magic, request.type, request.mode, request.sequence);
      }
      ++idle_polls;
      if (radio_read(0x09) & 1u)
      {
        ++idle_rpd; /* carrier above -64 dBm on channel 76 while nothing valid arrived */
      }
      if (now - last_poll_ms >= NRF_SILENCE_MS && now - last_report_ms >= NRF_IDLE_REPORT_MS)
      {
        NrfRegs regs;
        nrf_read_regs(&regs);
        consolef("[idle] no Zybo poll for %lu ms | rx checks=%lu, channel busy(RPD)=%lu\r\n",
                 (unsigned long)(now - last_poll_ms), (unsigned long)idle_polls,
                 (unsigned long)idle_rpd);
        nrf_print_regs("idle", &regs, 1);
        last_report_ms = now;
        idle_polls = idle_rpd = 0;
      }
#endif
#if NRF_AUTO_RECOVER
      if (now - last_poll_ms >= NRF_SILENCE_MS && now - last_check_ms >= NRF_CHECK_MS)
      {
        NrfRegs regs;
        nrf_read_regs(&regs);
        last_check_ms = now;
        const int wrong = !nrf_regs_ok(&regs, 1);
        const int forced = now - last_poll_ms >= NRF_FORCE_REINIT_MS &&
                           now - last_reinit_ms >= NRF_FORCE_REINIT_MS;
        if (wrong || forced)
        {
          consolef("[recover] %s -> radio_init()\r\n",
                   wrong ? "nRF registers differ from radio_init() values"
                         : "silent with correct registers");
          nrf_print_regs("before re-init", &regs, 1);
          while (!radio_init())
          {
            consolef("[recover] radio_init failed (spi_err=%lu), retry in 1 s\r\n",
                     (unsigned long)spi_errors);
            HAL_Delay(1000);
          }
          radio_listen();
          nrf_read_regs(&regs);
          nrf_print_regs("after re-init", &regs, 1);
          ++stats.recoveries;
          last_reinit_ms = HAL_GetTick();
        }
      }
#endif
#if NRF_DEBUG
      if (now - last_stats_ms >= NRF_STATS_MS)
      {
        consolef("[stats %lus] polls=%lu ACK_OK=%lu MAX_RT=%lu ACK_TIMEOUT=%lu invalid=%lu "
                 "ignored=%lu uno_no_reply=%lu mode_mismatch=%lu recover=%lu spi_err=%lu\r\n",
                 (unsigned long)((now - last_stats_ms) / 1000u), (unsigned long)stats.polls,
                 (unsigned long)stats.ack_ok, (unsigned long)stats.ack_max_rt,
                 (unsigned long)stats.ack_timeout, (unsigned long)stats.invalid,
                 (unsigned long)stats.ignored, (unsigned long)stats.uno_no_reply,
                 (unsigned long)stats.mode_mismatch, (unsigned long)stats.recoveries,
                 (unsigned long)spi_errors);
        memset(&stats, 0, sizeof stats);
        last_stats_ms = now;
      }
#endif
      HAL_Delay(1);
      continue;
    }

    const uint32_t rx_ms = HAL_GetTick();
    const uint32_t gap_ms = rx_ms - last_poll_ms;
    last_poll_ms = rx_ms;
    ++stats.polls;

    /* Stay in RX long enough to acknowledge any retransmitted request. */
    radio_wait_ms(RADIO_ACK_RX_GUARD_MS);
    radio_ce(0);

    RadioPacket reply = request;
    reply.type = RADIO_RESULT;
    reply.flags = 0;

    for (unsigned i = 0; i < SAMPLE_COUNT; ++i)
    {
      reply.samples[i] = 0;
    }

    const uint8_t picked = pick_sensor(request.metal_count, request.coil_count,
                                       request.flags);
    char detail[64] = "";
    const uint32_t measure_start = HAL_GetTick();
    if (request.mode == picked)
    {
      if (request.mode == METAL)
      {
        uint8_t byte = 0;
        const int uno = measure_metal(&reply, &byte);
        if (uno == UNO_NO_REPLY)
        {
          ++stats.uno_no_reply;
        }
        snprintf(detail, sizeof detail, "%s",
                 uno == UNO_OK ? "UNO ok" : uno == UNO_TX_FAIL ? "UNO TX fail"
                 : uno == UNO_NO_REPLY ? "UNO no reply in 340 ms" : "UNO bad byte");
        if (uno == UNO_BAD_BYTE)
        {
          snprintf(detail, sizeof detail, "UNO bad byte 0x%02X", byte);
        }
      }
      if (request.mode == COIL && adc_ready)
      {
        int32_t variance = 0;
        uint32_t raw = 0;
        const int adc = measure_coil(&reply, &variance, &raw);
        if (adc == 0)
        {
          snprintf(detail, sizeof detail, "ADC variance=%ld (hit>=%d)", (long)variance, 120 * 120);
        }
        else
        {
          snprintf(detail, sizeof detail, "ADC %s (raw=%lu)",
                   adc == 1 ? "start failed" : adc == 2 ? "conversion failed" : "saturated",
                   (unsigned long)raw);
        }
      }
      if (request.mode == COIL && !adc_ready)
      {
        snprintf(detail, sizeof detail, "ADC not ready");
      }
    }
    else
    {
      ++stats.mode_mismatch;
      snprintf(detail, sizeof detail, "mode mismatch: STM32 picks %s",
               picked == METAL ? "metal" : picked == COIL ? "coil" : "none");
    }
    const uint32_t measure_ms = HAL_GetTick() - measure_start;

    if (reply.flags & VALID)
    {
      if (reply.mode == METAL)
      {
        ++reply.metal_count;
      }
      if (reply.mode == COIL)
      {
        ++reply.coil_count;
      }
    }

    const RadioTxResult ack = radio_send(&reply);
    const unsigned retries = radio_read(0x08) & 0x0fu; /* OBSERVE_TX ARC_CNT of this reply */
    radio_listen();
    if (!(reply.flags & VALID))
    {
      ++stats.invalid;
    }
    if (ack == RADIO_ACK_OK)
    {
      ++stats.ack_ok;
    }
    else if (ack == RADIO_ACK_MAX_RT)
    {
      ++stats.ack_max_rt;
    }
    else
    {
      ++stats.ack_timeout;
    }

#if NRF_DEBUG
    consolef("Zybo poll seq=%u %s gap=%lums | valid=%u hit=%u | %s, %lums | reply ack=%s retries=%u, total %lums\r\n",
             (unsigned)reply.sequence, reply.mode == METAL ? "metal" : "coil",
             (unsigned long)gap_ms, (unsigned)((reply.flags & VALID) != 0),
             (unsigned)((reply.flags & HIT) != 0), detail, (unsigned long)measure_ms,
             radio_ack_label(ack), retries, (unsigned long)(HAL_GetTick() - rx_ms));
#else
    (void)gap_ms; (void)measure_ms; (void)retries; (void)detail;
    char line[96];
    snprintf(line, sizeof line,
             "Zybo poll seq=%u %s | valid=%u hit=%u ack=%s\r\n",
             (unsigned)reply.sequence,
             reply.mode == METAL ? "metal" : "coil",
             (unsigned)((reply.flags & VALID) != 0),
             (unsigned)((reply.flags & HIT) != 0),
             radio_ack_label(ack));
    console(line);
#endif
  }
  /* USER CODE END 3 */
}

void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};
  RCC_PeriphCLKInitTypeDef PeriphClkInit = {0};

  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI_DIV2;
  RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL16;

  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
                               | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
  {
    Error_Handler();
  }

  PeriphClkInit.PeriphClockSelection = RCC_PERIPHCLK_ADC;
  PeriphClkInit.AdcClockSelection = RCC_ADCPCLK2_DIV6;

  if (HAL_RCCEx_PeriphCLKConfig(&PeriphClkInit) != HAL_OK)
  {
    Error_Handler();
  }
}

static void MX_ADC1_Init(void)
{
  /* USER CODE BEGIN ADC1_Init 0 */
  /* USER CODE END ADC1_Init 0 */

  ADC_ChannelConfTypeDef sConfig = {0};

  /* USER CODE BEGIN ADC1_Init 1 */
  /* USER CODE END ADC1_Init 1 */

  hadc1.Instance = ADC1;
  hadc1.Init.ScanConvMode = ADC_SCAN_DISABLE;
  hadc1.Init.ContinuousConvMode = DISABLE;
  hadc1.Init.DiscontinuousConvMode = DISABLE;
  hadc1.Init.ExternalTrigConv = ADC_SOFTWARE_START;
  hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
  hadc1.Init.NbrOfConversion = 1;

  if (HAL_ADC_Init(&hadc1) != HAL_OK)
  {
    Error_Handler();
  }

  sConfig.Channel = ADC_CHANNEL_0;
  sConfig.Rank = ADC_REGULAR_RANK_1;
  sConfig.SamplingTime = ADC_SAMPLETIME_1CYCLE_5;

  if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
  {
    Error_Handler();
  }

  /* USER CODE BEGIN ADC1_Init 2 */
  sConfig.SamplingTime = ADC_SAMPLETIME_55CYCLES_5;
  if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE END ADC1_Init 2 */
}

static void MX_SPI1_Init(void)
{
  /* USER CODE BEGIN SPI1_Init 0 */
  /* USER CODE END SPI1_Init 0 */

  /* USER CODE BEGIN SPI1_Init 1 */
  /* USER CODE END SPI1_Init 1 */

  hspi1.Instance = SPI1;
  hspi1.Init.Mode = SPI_MODE_MASTER;
  hspi1.Init.Direction = SPI_DIRECTION_2LINES;
  hspi1.Init.DataSize = SPI_DATASIZE_8BIT;
  hspi1.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi1.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi1.Init.NSS = SPI_NSS_SOFT;
  hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_64;
  hspi1.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi1.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi1.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi1.Init.CRCPolynomial = 10;

  if (HAL_SPI_Init(&hspi1) != HAL_OK)
  {
    Error_Handler();
  }

  /* USER CODE BEGIN SPI1_Init 2 */
  /* USER CODE END SPI1_Init 2 */
}

static void MX_USART1_UART_Init(void)
{
  /* USER CODE BEGIN USART1_Init 0 */
  /* USER CODE END USART1_Init 0 */

  /* USER CODE BEGIN USART1_Init 1 */
  /* USER CODE END USART1_Init 1 */

  huart1.Instance = USART1;
  huart1.Init.BaudRate = 9600;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;

  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    Error_Handler();
  }

  /* USER CODE BEGIN USART1_Init 2 */
  /* USER CODE END USART1_Init 2 */
}

static void MX_USART2_UART_Init(void)
{
  /* USER CODE BEGIN USART2_Init 0 */
  /* USER CODE END USART2_Init 0 */

  /* USER CODE BEGIN USART2_Init 1 */
  /* USER CODE END USART2_Init 1 */

  huart2.Instance = USART2;
  huart2.Init.BaudRate = 115200;
  huart2.Init.WordLength = UART_WORDLENGTH_8B;
  huart2.Init.StopBits = UART_STOPBITS_1;
  huart2.Init.Parity = UART_PARITY_NONE;
  huart2.Init.Mode = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;

  if (HAL_UART_Init(&huart2) != HAL_OK)
  {
    Error_Handler();
  }

  /* USER CODE BEGIN USART2_Init 2 */
  /* USER CODE END USART2_Init 2 */
}

static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  /* USER CODE BEGIN MX_GPIO_Init_1 */
  /* USER CODE END MX_GPIO_Init_1 */

  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  GPIO_InitStruct.Pin = B1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(B1_GPIO_Port, &GPIO_InitStruct);

  HAL_NVIC_SetPriority(EXTI15_10_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);

  /* USER CODE BEGIN MX_GPIO_Init_2 */
  /* nRF24L01 CE and CSN. Preload safe levels before enabling output. */
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_0, GPIO_PIN_RESET);
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_1, GPIO_PIN_SET);
  GPIO_InitStruct.Pin = GPIO_PIN_0 | GPIO_PIN_1;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */
/* USER CODE END 4 */

void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
