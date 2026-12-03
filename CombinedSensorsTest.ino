#include <DHT.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <math.h>

// Pin assignments
const int DHT_PIN = 2;
const int TRIG_PIN = 9;
const int ECHO_PIN = 10;
const int DS18B20_PIN = 13;

// Sensor setup
DHT dht11(DHT_PIN, DHT11);
OneWire oneWire(DS18B20_PIN);
DallasTemperature ds18b20(&oneWire);

// Reading result types
struct DHT11Reading {
  float humidity;
  float temperatureC;
  bool valid;
};

struct HCSR04Reading {
  float distanceCm;
  bool valid;
};

struct DS18B20Reading {
  float temperatureC;
  bool valid;
};

// Initialize sensors
void beginDHT11() {
  dht11.begin();
}

void beginHCSR04() {
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  digitalWrite(TRIG_PIN, LOW);
}

void beginDS18B20() {
  ds18b20.begin();
}

// Read DHT11 once
DHT11Reading readDHT11() {
  DHT11Reading reading;

  reading.humidity = dht11.readHumidity();
  reading.temperatureC = dht11.readTemperature();
  reading.valid = !isnan(reading.humidity) &&
                  !isnan(reading.temperatureC);

  return reading;
}

// Read HC-SR04 once
HCSR04Reading readHCSR04() {
  HCSR04Reading reading;

  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  unsigned long duration = pulseIn(ECHO_PIN, HIGH, 30000UL);

  reading.valid = (duration > 0);
  reading.distanceCm = reading.valid
                         ? (duration * 0.0343f) / 2.0f
                         : 0.0f;

  return reading;
}

// Read DS18B20 once
DS18B20Reading readDS18B20() {
  DS18B20Reading reading;

  ds18b20.requestTemperatures();
  reading.temperatureC = ds18b20.getTempCByIndex(0);
  reading.valid = (reading.temperatureC != DEVICE_DISCONNECTED_C);

  return reading;
}

void setup() {
  Serial.begin(9600);

  beginDHT11();
  beginHCSR04();
  beginDS18B20();

  Serial.println("Sensor test started");
}

void loop() {
  DHT11Reading dht = readDHT11();
  HCSR04Reading sonar = readHCSR04();
  DS18B20Reading ds = readDS18B20();

  Serial.println("--- Sensor readings ---");

  if (dht.valid) {
    Serial.print("DHT11 humidity: ");
    Serial.print(dht.humidity);
    Serial.print("%, temperature: ");
    Serial.print(dht.temperatureC);
    Serial.println(" C");
  } else {
    Serial.println("DHT11 reading failed");
  }

  if (sonar.valid) {
    Serial.print("HC-SR04 distance: ");
    Serial.print(sonar.distanceCm);
    Serial.println(" cm");
  } else {
    Serial.println("HC-SR04: no echo received");
  }

  if (ds.valid) {
    Serial.print("DS18B20 temperature: ");
    Serial.print(ds.temperatureC);
    Serial.println(" C");
  } else {
    Serial.println("DS18B20 not found; check wiring and pull-up");
  }

  Serial.println();
  delay(2000);
}

