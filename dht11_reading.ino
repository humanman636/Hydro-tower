#include <DHT.h>
#include <math.h>

#define DHT11_PIN 2

DHT dht11(DHT11_PIN, DHT11);

struct DHT11Reading {
  float humidity;
  float temperatureC;
  bool valid;
};

void beginDHT11() {
  dht11.begin();
}

// Takes one reading when called and returns both values plus a success flag.
DHT11Reading readDHT11() {
  DHT11Reading reading;

  reading.humidity = dht11.readHumidity();
  reading.temperatureC = dht11.readTemperature();
  reading.valid = !isnan(reading.humidity) && !isnan(reading.temperatureC);

  return reading;
}

void setup() {
  Serial.begin(9600);
  beginDHT11();
}

void loop() {
  // Temporary test: call the function every 2 seconds.
  // In the main program, call readDHT11() from its sensor-interval code instead.
  DHT11Reading reading = readDHT11();

  if (reading.valid) {
    Serial.print("Humidity: ");
    Serial.print(reading.humidity);
    Serial.print("%  Temperature: ");
    Serial.print(reading.temperatureC);
    Serial.println(" C");
  } else {
    Serial.println("DHT11 read failed");
  }

  delay(2000);
}
