#include <Arduino_FreeRTOS.h>
#include <queue.h>
#include <SoftwareSerial.h>

/* D2 is a normalized, protected MDS-60 detection output. */
constexpr byte detector = 2;
constexpr byte powerEnable = 5;
SoftwareSerial wand(8, 9);  // RX, TX at 9600
QueueHandle_t requests;

void receiveTask(void *) {
  for (;;) {
    while (wand.available()) {
      const char command = wand.read();
      if (command == 'M') xQueueSend(requests, &command, 0);
    }
    vTaskDelay(1);
  }
}

void metalTask(void *) {
  char command;
  for (;;) {
    xQueueReceive(requests, &command, portMAX_DELAY);
    digitalWrite(powerEnable, HIGH);
    // Replace with the settling time measured on the actual MDS-60.
    vTaskDelay(pdMS_TO_TICKS(125) + 1);
    unsigned hits = 0;
    for (byte i = 0; i < 5; ++i) {
      hits += digitalRead(detector) == HIGH;
      vTaskDelay(1);
    }
    digitalWrite(powerEnable, LOW);
    wand.write(hits >= 3 ? '1' : '0');
  }
}

void setup() {
  pinMode(powerEnable, OUTPUT);
  digitalWrite(powerEnable, LOW);
  pinMode(detector, INPUT);
  wand.begin(9600);
  requests = xQueueCreate(1, sizeof(char));
  if (!requests ||
      xTaskCreate(metalTask, "Metal", 112, nullptr, 2, nullptr) != pdPASS ||
      xTaskCreate(receiveTask, "UART", 104, nullptr, 1, nullptr) != pdPASS) {
    for (;;) {}
  }
}

void loop() {}
