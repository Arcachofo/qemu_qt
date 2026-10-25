// Build with ESP8266 Arduino Core 3.1.2 for
// "NodeMCU 1.0 (ESP-12E Module)".

#include <ESP8266WiFi.h>

static const char *ssid = "Simu_Wifi";

void setup()
{
    Serial.begin(115200);
    Serial.println();
    Serial.println("ESP8266 WiFi scan/connect smoke");

    int count = WiFi.scanNetworks();
    Serial.printf("scan count=%d\n", count);
    for (int i = 0; i < count; ++i) {
        Serial.printf("AP %s channel=%d rssi=%d encryption=%d\n",
                      WiFi.SSID(i).c_str(), WiFi.channel(i), WiFi.RSSI(i),
                      static_cast<int>(WiFi.encryptionType(i)));
    }
    WiFi.scanDelete();

    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid);
}

void loop()
{
    static wl_status_t previous = WL_IDLE_STATUS;
    wl_status_t status = WiFi.status();

    if (status != previous) {
        previous = status;
        Serial.printf("WiFi status=%d\n", static_cast<int>(status));
        if (status == WL_CONNECTED) {
            Serial.printf("connected ssid=%s ip=%s gateway=%s channel=%d\n",
                          WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(),
                          WiFi.gatewayIP().toString().c_str(), WiFi.channel());
        }
    }
    delay(1000);
}
