#include <ESP8266WiFi.h>
#include <DNSServer.h>
#include <ESP8266WebServer.h>
#include <WiFiManager.h>
#include <ESP8266mDNS.h>
#include "time.h"

// ====== MAX CLIENTS ======
#define MAX_CLIENTS 10
WiFiServer server(80);
WiFiClient clients[MAX_CLIENTS];
bool scanActive[MAX_CLIENTS];
unsigned long lastCmd[MAX_CLIENTS];

// ====== Soil Moisture Sensor ======
#define MOIST_PIN A0

// Calibration values (NOTE: These should be configurable in a future update)
const int MOIST_RAW_WET = 300;
const int MOIST_RAW_DRY = 1023;

// ====== Timing and Intervals ======
unsigned long lastSend = 0;
const unsigned long SEND_INTERVAL_MS = 1000; // 1 second
const unsigned long CLIENT_TIMEOUT_MS = 5 * 60 * 1000; // 5 minutes

// ====== NTP / Time ======
const char* ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 8 * 3600;  // GMT+8 for Philippines
const int daylightOffset_sec = 0;

const char* daysOfTheWeek[7] = {
  "Sunday", "Monday", "Tuesday", "Wednesday",
  "Thursday", "Friday", "Saturday"
};

// ====== Function prototypes ======
String readSerialLineNonBlocking();
String processTemperatureField(const String &input);
int computeSoilMoisturePercent(int raw);
void sendSensorPacket(WiFiClient &c, const String &msg);

void setup() {
    Serial.begin(9600);
    delay(200);
    Serial.println("\nStarting ESP8266 TCP Server...");

    // Set up WiFiManager
    WiFiManager wifiManager;
    // wifiManager.resetSettings(); // Uncomment for testing

    // Fetches SSID and password and connects
    if (!wifiManager.autoConnect("SoilMateAP")) {
        Serial.println("Failed to connect and hit timeout");
        delay(3000);
        ESP.reset(); // Reset and try again
        delay(5000);
    }

    Serial.println("\nWiFi Connected!");
    Serial.print("IP Address: ");
    Serial.println(WiFi.localIP());

    // Start TCP server
    server.begin();
    server.setNoDelay(true);

    // Set up mDNS responder
    if (MDNS.begin("soilmate")) {
        Serial.println("MDNS responder started");
        MDNS.addService("telnet", "tcp", 80);
    } else {
        Serial.println("Error setting up MDNS responder!");
    }

    // Configure NTP time
    configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
}

void loop() {
    // ============================================================
    // 1. Assign NEW client into ANY empty slot
    // ============================================================
    WiFiClient incoming = server.available();
    if (incoming) {
        bool assigned = false;
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (!clients[i] || !clients[i].connected()) {
                clients[i].stop();
                clients[i] = incoming;
                scanActive[i] = false;
                lastCmd[i] = millis();
                Serial.printf("New client connected (slot %d)\n", i);
                assigned = true;
                break;
            }
        }
        if (!assigned) {
            incoming.stop();
            Serial.println("Server full. New client rejected.");
        }
    }

    // ============================================================
    // 2. Client cleanup and command processing
    // ============================================================
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!clients[i] || !clients[i].connected()) {
            if(clients[i]) clients[i].stop();
            continue;
        }

        // Timeout inactive clients
        if (millis() - lastCmd[i] > CLIENT_TIMEOUT_MS) {
            Serial.printf("Client %d timed out.\n", i);
            clients[i].stop();
            continue;
        }

        // Process incoming commands
        while(clients[i].available()) {
            String cmd = clients[i].readStringUntil('\n');
            cmd.trim();
            cmd.toUpperCase();

            if (cmd.length() > 0) {
                lastCmd[i] = millis(); // Update activity timer
                if (cmd == "STARTSCAN") {
                    scanActive[i] = true;
                    Serial.printf("Client %d started scan.\n", i);
                } else if (cmd == "STOPSCAN") {
                    scanActive[i] = false;
                    Serial.printf("Client %d stopped scan.\n", i);
                }
            }
        }
    }

    // ============================================================
    // 3. Read incoming sensor line from Arduino (non-blocking)
    // ============================================================
    String incomingData = readSerialLineNonBlocking();
    incomingData.trim();

    String fullData = "";
    if (incomingData.length() > 0) {
        incomingData = processTemperatureField(incomingData);

        int moistRaw = analogRead(MOIST_PIN);
        int soilMoist = computeSoilMoisturePercent(moistRaw);

        fullData = incomingData;
        if (fullData.length() > 0 && !fullData.endsWith(";"))
            fullData += ";";

        fullData += "MOIST:" + String(soilMoist) + "%;";
    }

    // ============================================================
    // 4. Loop through client array and send data
    // ============================================================
    if (fullData.length() > 0 && (millis() - lastSend >= SEND_INTERVAL_MS)) {
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i] && clients[i].connected() && scanActive[i]) {
                sendSensorPacket(clients[i], fullData);
            }
        }
        lastSend = millis();
    }

    MDNS.update();
    yield();
    delay(3);
}

// ============================================================
// Helper functions
// ============================================================
String readSerialLineNonBlocking() {
    String line = "";
    bool sawAny = false;

    while (Serial.available()) {
        sawAny = true;
        char c = Serial.read();
        if (c == '\r') continue;
        if (c == '\n') break;
        line += c;
        if (line.length() > 1024) break;
    }

    if (!sawAny) return "";
    line.trim();
    return line;
}

String processTemperatureField(const String &input) {
    if (input.length() == 0) return "";

    String lower = input;
    lower.toLowerCase();

    int idx = lower.indexOf("temp");
    if (idx < 0) return input;

    // Find the start of the number right after "temp"
    int numStart = -1;
    for (int i = idx + 4; i < lower.length(); i++) {
        char c = lower.charAt(i);
        if (isDigit(c) || c == '.' || c == '-') {
            numStart = i;
            break;
        }
    }

    if (numStart < 0) return input;

    // Extract the float value
    float tempValue = input.substring(numStart).toFloat();

    // Reconstruct the field with a clean integer value
    String tempKey = input.substring(idx, numStart);
    return tempKey + String(round(tempValue)) + "C";
}

int computeSoilMoisturePercent(int raw) {
    if (MOIST_RAW_DRY == MOIST_RAW_WET) return 0;
    long percent = map(constrain(raw, 0, 1023),
                       MOIST_RAW_DRY, MOIST_RAW_WET,
                       0, 100);
    return constrain(percent, 0, 100);
}

void sendSensorPacket(WiFiClient &c, const String &msg) {
    c.println(msg);
    yield();
}
