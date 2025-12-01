#include <ESP8266WiFi.h>

// ====== Wi-Fi credentials ======
// NOTE: It is not recommended to hardcode Wi-Fi credentials.
// Consider using a library like WiFiManager to allow for dynamic Wi-Fi configuration.
const char* ssid = "YOUR_SSID";
const char* password = "YOUR_PASSWORD";


// ====== MAX CLIENTS ======
#define MAX_CLIENTS 10
WiFiServer server(80);
WiFiClient clients[MAX_CLIENTS];
bool scanActive[MAX_CLIENTS]; // <-- ADDED: Track scan status for each client

// ====== Soil Moisture Sensor ======
#define MOIST_PIN A0

// Calibration values
const int MOIST_RAW_WET = 300;
const int MOIST_RAW_DRY = 1023;

// ====== Send Interval ======
unsigned long lastSend = 0;
unsigned long sendInterval = 1000; // 1 second

// ====== Function prototypes ======
String readSerialLineNonBlocking();
int computeSoilMoisturePercent(int raw);
void sendSensorPacket(int clientIndex, const String &msg);

void setup() {
    Serial.begin(9600);
    delay(200);

    Serial.println("\nStarting ESP8266 TCP Server...");

    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid, password);

    while (WiFi.status() != WL_CONNECTED) {
        delay(200);
        Serial.print(".");
        yield();
    }

    Serial.println("\nWiFi Connected!");
    Serial.print("IP Address: ");
    Serial.println(WiFi.localIP());

    // Start TCP server
    server.begin();
    server.setNoDelay(true);

    // ADDED: Initialize scanActive array
    for (int i = 0; i < MAX_CLIENTS; i++) {
        scanActive[i] = false;
    }
}

void loop() {
    // ============================================================
    // 1. Assign NEW client into ANY empty slot
    // ============================================================
    WiFiClient incoming = server.available();
    if (incoming) {
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (!clients[i] || !clients[i].connected()) {
                clients[i].stop();
                clients[i] = incoming;
                scanActive[i] = false; // <-- ADDED: Reset scan status for new client
                Serial.println("New client connected.");
                break;
            }
        }
    }

    // ============================================================
    // 1.5. Check for commands from clients
    // ============================================================
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i] && clients[i].connected() && clients[i].available()) {
            String command = clients[i].readStringUntil('\n');
            command.trim();
            if (command.equalsIgnoreCase("STARTSCAN")) {
                scanActive[i] = true;
                Serial.printf("Client %d started scanning.\n", i);
            } else if (command.equalsIgnoreCase("STOPSCAN")) {
                scanActive[i] = false;
                Serial.printf("Client %d stopped scanning.\n", i);
            }
        }
    }


    // ============================================================
    // 2. Read incoming sensor line from Arduino (non-blocking)
    // ============================================================
    String incomingData = readSerialLineNonBlocking();
    incomingData.trim();

    // Only process after receiving a full line
    String fullData = "";
    if (incomingData.length() > 0) {
        // Standardize the incoming data by removing extra spaces and ensuring a trailing semicolon
        String standardizedData = incomingData;
        standardizedData.replace(" ", "");
        if (!standardizedData.endsWith(";")) {
            standardizedData += ";";
        }

        int moistRaw = analogRead(MOIST_PIN);
        int soilMoist = computeSoilMoisturePercent(moistRaw);

        // Append the moisture data in the standardized key-value format
        fullData = standardizedData + "moist:" + String(soilMoist) + ";";
    }

    // ============================================================
    // 3. Loop through client array and send data
    // ============================================================
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i] && !clients[i].connected()) {
            clients[i].stop();
            scanActive[i] = false; // <-- ADDED: Reset scan status
        }

        if (clients[i] && clients[i].connected()) {
            if (scanActive[i] && millis() - lastSend >= sendInterval) { // <-- MODIFIED: Check scanActive flag
                if (fullData.length() > 0)
                    sendSensorPacket(i, fullData);
            }
        }
    }

    if (millis() - lastSend >= sendInterval)
        lastSend = millis();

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

int computeSoilMoisturePercent(int raw) {
    if (MOIST_RAW_DRY == MOIST_RAW_WET) return 0;
    long percent = map(constrain(raw, 0, 1023),
                       MOIST_RAW_DRY, MOIST_RAW_WET,
                       0, 100);
    return constrain(percent, 0, 100);
}

void sendSensorPacket(int clientIndex, const String &msg) {
    if (clients[clientIndex].println(msg) == 0) {
        // If the write fails, the client has likely disconnected.
        scanActive[clientIndex] = false;
        Serial.printf("Client %d disconnected (write failed).\n", clientIndex);
    }
    yield();
}
