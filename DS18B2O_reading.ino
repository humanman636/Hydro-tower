#include <OneWire.h>
#include <DallasTemperature.h>

const int SENSOR_PIN = 13;

OneWire oneWire(SENSOR_PIN);
DallasTemperature tempSensor(&oneWire);

struct DS18B20Reading {
  float temperatureC;
  bool valid;
};

void beginDS18B20() {
  tempSensor.begin();
}

// Takes one reading when called.
DS18B20Reading readDS18B20() {
  DS18B20Reading reading;

  tempSensor.requestTemperatures();
  reading.temperatureC = tempSensor.getTempCByIndex(0);
  reading.valid = (reading.temperatureC != DEVICE_DISCONNECTED_C);

  return reading;
}

void setup() {
  Serial.begin(9600);
  beginDS18B20();
}

void loop() {
  // Temporary test: take a reading about once per second.
  // In the main program, call readDS18B20() during its sensor interval.
  DS18B20Reading reading = readDS18B20();

  if (reading.valid) {
    Serial.print("Temperature: ");
    Serial.print(reading.temperatureC);
    Serial.println(" C");
  } else {
    Serial.println("Sensor not found — check wiring and pull-up");
  }

  delay(1000);
}
