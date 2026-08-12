#include <Arduino.h>

// On-board LED pin is usually GPIO 2 on ESP32 / ESPduino-32
#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif

void setup() {
    Serial.begin(115200);
    delay(1000);
    
    pinMode(LED_BUILTIN, OUTPUT);
    
    Serial.println("\n=================================");
    Serial.println("🚀 ESP32 Upload & Blink Test Active");
    Serial.println("=================================");
}

void loop() {
    digitalWrite(LED_BUILTIN, HIGH);
    Serial.println("LED is ON (GPIO 2 - HIGH)");
    delay(1000);

    digitalWrite(LED_BUILTIN, LOW);
    Serial.println("LED is OFF (GPIO 2 - LOW)");
    delay(1000);
}
