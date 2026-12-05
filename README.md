# Hydro-tower

Cyber Physical Systems final project — a small, single-level hydroponic tower for our course.

## System diagram

![Hydroponic tower system diagram](docs/hydro-tower-system-diagram.png)

![Hydroponic tower state diagram](docs/statediagram.png)

![Hydroponic tower state diagram](docs/pump.png)

## Hardware list

| Component | Model | Function | Arduino connection | Datasheet / reference |
|---|---|---|---|---|
| Microcontroller board | **Arduino MKR WiFi 1010 — model needs to be verified** | Controls the sensors and water pump and provides Wi-Fi connectivity | Main controller; TBD | [Arduino MKR WiFi 1010 documentation](https://docs.arduino.cc/hardware/mkr-wifi-1010/) |
| PIR motion sensor | PIR Motion Sensor v1.2 | Detects nearby movement | TBD | [Seeed Studio PIR Motion Sensor reference](https://github.com/Seeed-Studio/PIR_Motion_Sensor) |
| Air temperature and humidity sensor | DHT11 | Measures ambient temperature and relative humidity | TBD | [DHT11 datasheet](https://www.alldatasheet.com/datasheet-pdf/pdf/1132226/ETC/DHT11.html) |
| Ultrasonic distance sensor | HC-SR04 | Measures distance and estimates the water level | TBD | [HC-SR04 manual](https://cdn.sparkfun.com/datasheets/Sensors/Proximity/HCSR04.pdf) |
| Water pump | ANSELF Brushless DC Pump DC30C | Circulates water through the hydroponic system | TBD | [[](https://www.mouser.com/catalog/specsheets/Seeed_101020020.pdf)](https://manuals.plus/anself/ultra-quiet-mini-brushless-water-pump-manual) |
| Water temperature sensor | HY VW-1 106 01 — model uncertain | Measures water temperature | TBD | [TBD — model is currently uncertain](https://www.mouser.com/datasheet/2/758/DHT11-Technical-Data-Sheet-Translated-Version-1143054.pdf) |
| Soil moisture sensor module | YL-38 + YL-69 | Measures soil or growing-medium moisture | TBD | [TBD — exact manufacturer documentation required](https://sigrow.com/solutions/soil-mini/?gad_source=1&gad_campaignid=23718194294&gclid=CjwKCAiAlKrYBhBuEiwA4o3xo0Gvh7dJyqYd8CIb_zg7TK8FvTlZTc5ufs0FQxacdteBTyZbMhAYYhoCu3oQAvD_BwE#Get-the-Specs) |

## How it works

The Arduino periodically reads the connected sensors and sends measurement data over Wi-Fi.

At a configurable interval, the Arduino activates the water pump to irrigate the tower. It compares each measured value with configurable thresholds and sends an alert when a parameter exceeds its allowed range.

Users can view sensor readings and alerts online and update system settings, including measurement intervals, watering intervals, and threshold values.

### Basic control cycle

1. Read sensor measurements at the configured interval.
2. Compare readings with the configured thresholds.
3. Send an online alert if a reading is outside its allowed range.
4. Run the water pump according to the configured watering schedule.
5. Make readings, alerts, and configuration available online over Wi-Fi.

### Connection status

The Arduino port assignments are marked as **TBD** and will be updated after the final pin layout is selected.
