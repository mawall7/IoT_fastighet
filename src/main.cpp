// #include "secrets.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include <MQTTClient.h>
#include <WiFi.h>
#include "secrets.h"

// Byt ut till din dators lokala IP-adress (kör 'ipconfig' i PowerShell)
const char *LOCAL_MQTT_SERVER = "192.168.43.228";
const int LOCAL_MQTT_PORT = 1883;
const char *PUBLISH_TOPIC = "sensors/esp32/telemetry";
const char *MOTION_TOPIC = "sensors/esp32/motion";

const char WIFI_SSID[] = "AndroidAPB7D2";
// const char WIFI_PASSWORD[] = ;

#define DHTPIN 4
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

const int PIR_PIN = D2;
int lastMotionState = LOW; // Minns förra läget

WiFiClient net;
MQTTClient client(1024);

char THINGNAME[13];
unsigned long sendInterval = 5000;

int reconnectAttempts = 0;
const int maxReconnectAttempts = 5;

unsigned long wifiLostTime = 0;
unsigned long lastWifiReconnectAttempt = 0;
unsigned long lastMqttReconnectAttempt = 0;

void setThingName()
{
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(THINGNAME, sizeof(THINGNAME), "%02X%02X%02X%02X%02X%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void setupWiFi()
{
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true); // FreeRTOS sköter återanslutning i bakgrunden
  WiFi.persistent(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.print("Ansluter till WiFi vid start");
  int wifiTries = 0;
  while (WiFi.status() != WL_CONNECTED && wifiTries < 20)
  {
    delay(500);
    Serial.print(".");
    wifiTries++;
  }

  if (WiFi.status() == WL_CONNECTED)
  {
    Serial.println("\nWiFi anslutet!");
  }
  else
  {
    Serial.println("\nKunde inte ansluta vid start – fortsätter försöka i bakgrunden...");
  }
}

void maintainConnection()
{
  // 1. Hantera WiFi utan att blockera loop()
  if (WiFi.status() != WL_CONNECTED)
  {
    unsigned long now = millis();

    if (wifiLostTime == 0)
    {
      wifiLostTime = now;
      Serial.println("WiFi tappades! Låter bakgrunden återansluta...");
    }

    // Om det fortfarande är nere efter 10 sek: tvinga fram en reconnect var 10:e sek
    if (now - lastWifiReconnectAttempt >= 10000)
    {
      lastWifiReconnectAttempt = now;
      Serial.println("Tvingar WiFi.reconnect()...");
      WiFi.disconnect();
      WiFi.reconnect();
    }

    // Säkerhetsventil: Om helt offline i över 60 sek -> starta om ESP32
    if (now - wifiLostTime >= 60000)
    {
      Serial.println("WiFi nere i 60 sek! Startar om ESP32 för ren omstart...");
      ESP.restart();
    }

    return; // Gå inte vidare till MQTT förrän WiFi är uppe igen
  }

  // Återställ timern så fort WiFi är tillbaka
  if (wifiLostTime != 0)
  {
    Serial.println("WiFi är tillbaka!");
    wifiLostTime = 0;
  }

  // 2. Hantera MQTT utan att blockera loop()
  if (!client.connected())
  {
    unsigned long now = millis();
    if (now - lastMqttReconnectAttempt >= 5000)
    {
      lastMqttReconnectAttempt = now;
      Serial.println("MQTT frånkopplad! Återansluter till Mosquitto...");

      if (client.connect(THINGNAME))
      {
        Serial.println("MQTT återansluten!");
        reconnectAttempts = 0;
      }
      else
      {
        reconnectAttempts++;
        Serial.print("MQTT reconnect misslyckades! Försök: ");
        Serial.println(reconnectAttempts);

        if (reconnectAttempts >= maxReconnectAttempts)
        {
          Serial.println("Max antal försök nått! Startar om ESP32...");
          ESP.restart();
        }
      }
    }
  }
}

void sendTelemetry()
{
  if (!client.connected())
    return;

  float temperature = dht.readTemperature();
  float humidity = dht.readHumidity();

  if (isnan(temperature) || isnan(humidity))
  {
    Serial.println("Kunde inte läsa DHT11-sensorn!");
    return;
  }

  JsonDocument doc;
  doc["deviceId"] = THINGNAME;
  doc["temperature"] = temperature;
  doc["humidity"] = humidity;

  String payload;
  serializeJson(doc, payload);

  Serial.println("Skickar till gateway: " + payload);
  client.publish(PUBLISH_TOPIC, payload);
}

void sendMotionEvent(bool motionDetected)
{
  JsonDocument doc_m;
  doc_m["deviceId"] = THINGNAME;
  doc_m["motion"] = motionDetected;
  String payload_m;
  serializeJson(doc_m, payload_m);
  Serial.println("Skickar till gateway: " + payload_m);

  client.publish(MOTION_TOPIC, payload_m);
}

void handleMotion() // flankdetektering
{
  int currentState = digitalRead(PIR_PIN);

  // 1. Trigger: Gick precis från LOW till HIGH -> Skicka EN gång!
  if (currentState == HIGH && lastMotionState == LOW)
  {
    Serial.println("Rörelse startade! Skickar MQTT...");
    sendMotionEvent(true);
  }
  // 2. Återställning: Gick precis från HIGH till LOW -> Redo igen!
  else if (currentState == LOW && lastMotionState == HIGH)
  {
    Serial.println("Rörelse upphörde (sensorn är LOW igen).");
    sendMotionEvent(false); // Valfritt: ta bort denna rad om du bara vill skicka vid 'true'
  }

  // Spara nuvarande läge till nästa varv i loop()
  lastMotionState = currentState;
}

void setup()
{
  Serial.begin(115200);
  delay(1000);

  pinMode(PIR_PIN, INPUT); // VIKTIGT! Saknades tidigare
  lastMotionState = digitalRead(PIR_PIN);

  dht.begin();
  setThingName();

  // setupWiFi();

  // client.begin(LOCAL_MQTT_SERVER, LOCAL_MQTT_PORT, net);
  // maintainConnection();
}

void loop()
{
  // client.loop();
  // maintainConnection();

  handleMotion();

  static unsigned long lastSend = 0;
  if (millis() - lastSend >= sendInterval)
  {
    lastSend = millis();
    sendTelemetry();
  }
}

// // #include "secrets.h"
// #include <Arduino.h>
// #include <ArduinoJson.h>
// #include <DHT.h>
// #include <MQTTClient.h>
// #include <WiFi.h>

// // Byt ut till din dators lokala IP-adress (kör 'ipconfig' i PowerShell)
// const char *LOCAL_MQTT_SERVER = "192.168.43.228";
// const int LOCAL_MQTT_PORT = 1883;
// const char *PUBLISH_TOPIC = "sensors/esp32/telemetry";

// const char WIFI_SSID[] = "AndroidAPB7D2";
// const char WIFI_PASSWORD[] = "eree0104";

// #define DHTPIN 4
// #define DHTTYPE DHT11
// DHT dht(DHTPIN, DHTTYPE);

// WiFiClient net;
// MQTTClient client(1024);

// char THINGNAME[13];
// unsigned long sendInterval = 5000;

// int reconnectAttempts = 0;
// const int maxReconnectAttempts = 5;

// void setThingName()
// {
//   uint8_t mac[6];
//   WiFi.macAddress(mac);
//   snprintf(THINGNAME, sizeof(THINGNAME), "%02X%02X%02X%02X%02X%02X",
//            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
// }

// void connectWiFi()
// {
//   if (WiFi.status() == WL_CONNECTED)
//     return;

//   WiFi.mode(WIFI_STA);
//   WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

//   Serial.print("Ansluter till WiFi");
//   int wifiTries = 0;
//   while (WiFi.status() != WL_CONNECTED && wifiTries < 20)
//   {
//     delay(500);
//     Serial.print(".");
//     wifiTries++;
//   }

//   if (WiFi.status() == WL_CONNECTED)
//   {
//     Serial.println("\nWiFi anslutet!");
//   }
//   else
//   {
//     Serial.println("\nKunde inte ansluta till WiFi!");
//   }
// }

// void maintainConnection()
// {
//   if (WiFi.status() != WL_CONNECTED)
//   {
//     Serial.println("WiFi tappades! Försöker återansluta...");
//     connectWiFi();
//     return;
//   }

//   if (!client.connected())
//   {
//     Serial.println("MQTT frånkopplad! Återansluter till Mosquitto...");

//     if (client.connect(THINGNAME))
//     {
//       Serial.println("MQTT återansluten!");
//       reconnectAttempts = 0;
//     }
//     else
//     {
//       reconnectAttempts++;
//       Serial.print("MQTT reconnect misslyckades! Försök: ");
//       Serial.println(reconnectAttempts);

//       if (reconnectAttempts >= maxReconnectAttempts)
//       {
//         Serial.println("Max antal försök nått! Startar om ESP32...");
//         delay(1000);
//         ESP.restart();
//       }
//       delay(2000);
//     }
//   }
// }

// void sendTelemetry()
// {
//   float temperature = dht.readTemperature();
//   float humidity = dht.readHumidity();

//   if (isnan(temperature) || isnan(humidity))
//   {
//     Serial.println("Kunde inte läsa DHT11-sensorn!");
//     return;
//   }

//   JsonDocument doc;
//   doc["deviceId"] = THINGNAME;
//   doc["temperature"] = temperature;
//   doc["humidity"] = humidity;

//   String payload;
//   serializeJson(doc, payload);

//   Serial.println("Skickar till gateway: " + payload);
//   client.publish(PUBLISH_TOPIC, payload);
// }

// void setup()
// {
//   Serial.begin(115200);
//   dht.begin();
//   setThingName();
//   connectWiFi();

//   client.begin(LOCAL_MQTT_SERVER, LOCAL_MQTT_PORT, net);
//   maintainConnection();
// }

// void loop()
// {
//   client.loop();
//   maintainConnection();

//   static unsigned long lastSend = 0;
//   if (millis() - lastSend >= sendInterval)
//   {
//     lastSend = millis();
//     sendTelemetry();
//   }
// }
