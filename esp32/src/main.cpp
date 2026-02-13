#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <Arduino_GFX_Library.h>
#include <Wire.h>
#include "TCA9554.h"
#include "TouchDrvFT6X36.hpp"
#include "config.h"

// Display
Arduino_DataBus *bus = new Arduino_ESP32SPI(
    LCD_DC, LCD_CS, SPI_SCLK, SPI_MOSI, SPI_MISO);
Arduino_GFX *gfx = new Arduino_ST7796(
    bus, LCD_RST, 0 /* rotation */, true, LCD_HOR_RES, LCD_VER_RES);

// IO expander for LCD reset
TCA9554 tca(TCA9554_ADDR);

// Touch
TouchDrvFT6X36 touch;

// MQTT
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

// State
struct Task {
    char subject[64];
    char status[16];
};

static const int MAX_TASKS = 20;
Task tasks[MAX_TASKS];
int taskCount = 0;
char claudeStatus[32] = "idle";
bool hasReceivedStatus = false;
char claudeReason[32] = "";
char lastTimestamp[32] = "";
char workingDir[128] = "";
char gitBranch[64] = "";
char claudeVersion[32] = "";
char claudeModel[32] = "";
char contextLeft[8] = "";
bool newData = false;

// Approval request state
struct ApprovalRequest {
    char id[64];
    char tool[32];
    char summary[96];
    char detail[200];
    bool pending;
};
ApprovalRequest approval = {"", "", "", "", false};

// Menu state
enum Screen { SCREEN_STATUS, SCREEN_TASKS, SCREEN_INFO, SCREEN_APPROVAL };
Screen currentScreen = SCREEN_STATUS;
Screen previousScreen = SCREEN_STATUS;
bool screenDirty = true;

// Menu bar touch zones (bottom of screen)
#define MENU_BAR_H    48
#define MENU_Y        (LCD_VER_RES - MENU_BAR_H)
#define MENU_BTN_W    (LCD_HOR_RES / 3)

// Colors
#define COLOR_BG       gfx->color565(18, 18, 24)
#define COLOR_HEADER   gfx->color565(139, 92, 246)   // purple
#define COLOR_ACCENT   gfx->color565(167, 139, 250)   // lighter purple
#define COLOR_WAITING  gfx->color565(250, 204, 21)    // yellow
#define COLOR_WORKING  gfx->color565(34, 197, 94)     // green
#define COLOR_DONE     gfx->color565(34, 197, 94)     // green
#define COLOR_PENDING  gfx->color565(100, 100, 120)   // gray
#define COLOR_PROGRESS gfx->color565(56, 189, 248)    // cyan
#define COLOR_TEXT     gfx->color565(229, 229, 229)    // light gray
#define COLOR_DIM      gfx->color565(100, 100, 120)   // dim gray
#define COLOR_DIVIDER  gfx->color565(40, 40, 55)
#define COLOR_MENU_BG  gfx->color565(28, 28, 38)
#define COLOR_MENU_ACT gfx->color565(139, 92, 246)    // active tab

// LCD reset via IO expander
void lcd_reset() {
    tca.write1(TCA_LCD_RST, 1);
    delay(10);
    tca.write1(TCA_LCD_RST, 0);
    delay(10);
    tca.write1(TCA_LCD_RST, 1);
    delay(200);
}

void connectWifi() {
    gfx->fillScreen(COLOR_BG);
    gfx->setCursor(10, 40);
    gfx->setTextColor(COLOR_HEADER);
    gfx->setTextSize(2);
    gfx->println("Lloyd Pager 3000");
    gfx->println();
    gfx->setTextColor(COLOR_TEXT);
    gfx->println("Connecting WiFi...");

    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 30) {
        delay(500);
        gfx->print(".");
        attempts++;
    }

    if (WiFi.status() == WL_CONNECTED) {
        gfx->println();
        gfx->setTextColor(COLOR_DONE);
        gfx->print("Connected: ");
        gfx->println(WiFi.localIP());
    } else {
        gfx->setTextColor(gfx->color565(239, 68, 68));
        gfx->println("\nWiFi failed!");
    }
    delay(1500);
}

void onMqttMessage(char *topic, byte *payload, unsigned int length) {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, payload, length);
    if (err) {
        Serial.printf("JSON parse error: %s\n", err.c_str());
        return;
    }

    // Approval request
    if (strcmp(topic, "claude/approval/request") == 0) {
        strlcpy(approval.id, doc["id"] | "", sizeof(approval.id));
        strlcpy(approval.tool, doc["tool"] | "?", sizeof(approval.tool));
        strlcpy(approval.summary, doc["summary"] | "", sizeof(approval.summary));
        strlcpy(approval.detail, doc["detail"] | "", sizeof(approval.detail));
        approval.pending = true;
        previousScreen = currentScreen;
        currentScreen = SCREEN_APPROVAL;
        screenDirty = true;
        Serial.printf("APPROVAL: tool=%s summary=%s\n", approval.tool, approval.summary);
        return;
    }

    // Status update
    strlcpy(claudeStatus, doc["status"] | "unknown", sizeof(claudeStatus));
    strlcpy(claudeReason, doc["reason"] | "", sizeof(claudeReason));
    strlcpy(lastTimestamp, doc["timestamp"] | "", sizeof(lastTimestamp));
    strlcpy(workingDir, doc["working_dir"] | "", sizeof(workingDir));
    strlcpy(gitBranch, doc["branch"] | "", sizeof(gitBranch));
    strlcpy(claudeVersion, doc["version"] | "", sizeof(claudeVersion));
    strlcpy(claudeModel, doc["model"] | "", sizeof(claudeModel));
    strlcpy(contextLeft, doc["context_left"] | "", sizeof(contextLeft));

    taskCount = 0;
    JsonArray todoArr = doc["todos"].as<JsonArray>();
    for (JsonVariant v : todoArr) {
        if (taskCount >= MAX_TASKS) break;
        strlcpy(tasks[taskCount].subject, v["subject"] | "?", sizeof(tasks[taskCount].subject));
        strlcpy(tasks[taskCount].status, v["status"] | "?", sizeof(tasks[taskCount].status));
        taskCount++;
    }

    hasReceivedStatus = true;
    newData = true;
    screenDirty = true;
    Serial.printf("MQTT: status=%s reason=%s tasks=%d\n", claudeStatus, claudeReason, taskCount);
}

unsigned long lastMqttAttempt = 0;
#define MQTT_RETRY_MS 5000

void connectMqtt() {
    if (mqtt.connected()) return;

    unsigned long now = millis();
    if (now - lastMqttAttempt < MQTT_RETRY_MS) return;
    lastMqttAttempt = now;

    Serial.println("Connecting MQTT...");
    bool connected;
    if (strlen(MQTT_USER) > 0) {
        connected = mqtt.connect(MQTT_CLIENT, MQTT_USER, MQTT_PASS);
    } else {
        connected = mqtt.connect(MQTT_CLIENT);
    }

    if (connected) {
        Serial.println("MQTT connected");
        mqtt.subscribe(MQTT_TOPIC);
        mqtt.subscribe("claude/approval/request");
    } else {
        Serial.printf("MQTT failed, rc=%d retrying in %ds\n", mqtt.state(), MQTT_RETRY_MS / 1000);
    }
}

// ── Draw helpers ──

void drawHeader() {
    gfx->fillRect(0, 0, LCD_HOR_RES, 50, COLOR_HEADER);
    gfx->setCursor(10, 6);
    gfx->setTextColor(0xFFFF);
    gfx->setTextSize(2);
    gfx->print("Lloyd Pager 3000");

    // Status badge on second line of header
    uint16_t badgeColor;
    const char *badgeLabel;
    if (!hasReceivedStatus) {
        badgeColor = mqtt.connected() ? COLOR_PROGRESS : COLOR_DIM;
        badgeLabel = mqtt.connected() ? "ready" : "connecting";
    } else if (strcmp(claudeStatus, "waiting") == 0) {
        badgeColor = COLOR_WAITING;
        badgeLabel = claudeStatus;
    } else {
        badgeColor = COLOR_WORKING;
        badgeLabel = claudeStatus;
    }

    gfx->fillRoundRect(10, 28, 120, 18, 4, badgeColor);
    gfx->setCursor(16, 30);
    gfx->setTextColor(COLOR_BG);
    gfx->setTextSize(1);
    gfx->print(badgeLabel);

    // Timestamp on the right
    if (strlen(lastTimestamp) > 0) {
        // Show just the time portion (HH:MM:SS)
        const char *timeStr = lastTimestamp;
        const char *t = strchr(lastTimestamp, 'T');
        if (t) timeStr = t + 1;
        char timeBuf[9] = {0};
        strlcpy(timeBuf, timeStr, sizeof(timeBuf));

        gfx->setCursor(LCD_HOR_RES - 60, 30);
        gfx->setTextColor(COLOR_ACCENT);
        gfx->setTextSize(1);
        gfx->print(timeBuf);
    }
}

void drawMenuBar() {
    gfx->fillRect(0, MENU_Y, LCD_HOR_RES, MENU_BAR_H, COLOR_MENU_BG);
    gfx->drawFastHLine(0, MENU_Y, LCD_HOR_RES, COLOR_DIVIDER);

    const char *labels[] = {"Status", "Tasks", "Info"};
    Screen screens[] = {SCREEN_STATUS, SCREEN_TASKS, SCREEN_INFO};

    for (int i = 0; i < 3; i++) {
        int x = i * MENU_BTN_W;
        bool active = (currentScreen == screens[i]);

        if (active) {
            gfx->fillRect(x, MENU_Y + 1, MENU_BTN_W, 3, COLOR_MENU_ACT);
        }

        gfx->setCursor(x + (MENU_BTN_W / 2) - (strlen(labels[i]) * 6), MENU_Y + 18);
        gfx->setTextColor(active ? COLOR_MENU_ACT : COLOR_DIM);
        gfx->setTextSize(2);
        gfx->print(labels[i]);
    }
}

void drawStatusScreen() {
    int y = 58;

    bool isWaiting = (strcmp(claudeStatus, "waiting") == 0);

    if (!hasReceivedStatus) {
        // No hook has fired yet — show connection status
        gfx->setCursor(20, y);
        gfx->setTextColor(COLOR_DIM);
        gfx->setTextSize(2);
        gfx->println("Ready");
        y += 28;

        gfx->setCursor(20, y);
        gfx->setTextSize(1);
        gfx->printf("WiFi: %s", WiFi.isConnected() ? "OK" : "...");
        y += 14;
        gfx->setCursor(20, y);
        gfx->printf("MQTT: %s", mqtt.connected() ? "OK" : "...");
        y += 14;
        gfx->setCursor(20, y);
        gfx->println("Waiting for Claude Code...");
        y += 20;
    } else if (isWaiting) {
        // Big obvious "YOUR TURN" banner
        gfx->fillRoundRect(10, y, LCD_HOR_RES - 20, 50, 8, COLOR_WAITING);
        gfx->setCursor(50, y + 12);
        gfx->setTextColor(COLOR_BG);
        gfx->setTextSize(3);
        gfx->print("YOUR TURN");
        y += 60;

        if (strlen(claudeReason) > 0) {
            gfx->setCursor(20, y);
            gfx->setTextColor(COLOR_DIM);
            gfx->setTextSize(1);
            gfx->printf("stopped: %s", claudeReason);
            y += 16;
        }
    } else {
        gfx->setCursor(20, y);
        gfx->setTextColor(COLOR_TEXT);
        gfx->setTextSize(2);
        gfx->print("Status: ");
        uint16_t sc = COLOR_WORKING;
        gfx->setTextColor(sc);
        gfx->println(claudeStatus);
        y += 30;
    }

    y += 6;
    gfx->drawFastHLine(10, y, LCD_HOR_RES - 20, COLOR_DIVIDER);
    y += 10;

    // Working directory
    if (strlen(workingDir) > 0) {
        gfx->setCursor(14, y);
        gfx->setTextColor(COLOR_DIM);
        gfx->setTextSize(1);
        const char *dir = workingDir;
        if (strlen(dir) > 48) dir = dir + strlen(dir) - 48;
        gfx->print(dir);
        y += 14;
    }

    // Task summary
    int completed = 0, inProgress = 0, pending = 0;
    for (int i = 0; i < taskCount; i++) {
        if (strcmp(tasks[i].status, "completed") == 0) completed++;
        else if (strcmp(tasks[i].status, "in_progress") == 0) inProgress++;
        else pending++;
    }

    gfx->setCursor(20, y);
    gfx->setTextColor(COLOR_ACCENT);
    gfx->setTextSize(1);
    gfx->print("Task Summary:");
    y += 16;

    gfx->setCursor(30, y);
    gfx->setTextColor(COLOR_DONE);
    gfx->setTextSize(2);
    gfx->printf("%d done", completed);
    y += 24;

    gfx->setCursor(30, y);
    gfx->setTextColor(COLOR_PROGRESS);
    gfx->printf("%d active", inProgress);
    y += 24;

    gfx->setCursor(30, y);
    gfx->setTextColor(COLOR_PENDING);
    gfx->printf("%d pending", pending);
    y += 30;

    // Session info — model | branch | version (below task summary, bigger)
    if (hasReceivedStatus) {
        gfx->drawFastHLine(10, y, LCD_HOR_RES - 20, COLOR_DIVIDER);
        y += 10;

        gfx->fillRoundRect(10, y, LCD_HOR_RES - 20, 36, 6, COLOR_MENU_BG);
        int infoX = 18;
        int infoY = y + 8;

        gfx->setTextSize(2);

        // Model
        if (strlen(claudeModel) > 0) {
            gfx->setCursor(infoX, infoY);
            gfx->setTextColor(COLOR_PROGRESS);
            gfx->printf("[%s]", claudeModel);
            infoX += (strlen(claudeModel) + 2) * 12 + 4;
        }

        // Branch
        if (strlen(gitBranch) > 0) {
            gfx->setCursor(infoX, infoY);
            gfx->setTextColor(COLOR_DONE);
            gfx->print(gitBranch);
            infoX += strlen(gitBranch) * 12 + 4;
        }

        // Context left
        if (strlen(contextLeft) > 0) {
            gfx->setCursor(infoX, infoY);
            int pct = atoi(contextLeft);
            if (pct > 50) gfx->setTextColor(COLOR_DONE);
            else if (pct > 25) gfx->setTextColor(COLOR_WAITING);
            else gfx->setTextColor(gfx->color565(239, 68, 68)); // red
            gfx->printf("(%s%%)", contextLeft);
        }

        y += 42;

        // Version on next line
        if (strlen(claudeVersion) > 0) {
            gfx->setCursor(18, y);
            gfx->setTextColor(COLOR_DIM);
            gfx->setTextSize(1);
            gfx->print(claudeVersion);
        }
    }
}

void drawTasksScreen() {
    int y = 58;

    gfx->setCursor(10, y);
    gfx->setTextColor(COLOR_TEXT);
    gfx->setTextSize(2);
    gfx->printf("Tasks (%d)", taskCount);
    y += 28;

    gfx->drawFastHLine(10, y, LCD_HOR_RES - 20, COLOR_DIVIDER);
    y += 8;

    if (taskCount == 0) {
        gfx->setCursor(20, y + 20);
        gfx->setTextColor(COLOR_DIM);
        gfx->setTextSize(2);
        gfx->print("No tasks yet");
        return;
    }

    int maxY = MENU_Y - 10;
    for (int i = 0; i < taskCount && y < maxY; i++) {
        uint16_t dotColor = COLOR_PENDING;
        const char *icon = " ";
        if (strcmp(tasks[i].status, "completed") == 0) {
            dotColor = COLOR_DONE;
            icon = "OK";
        } else if (strcmp(tasks[i].status, "in_progress") == 0) {
            dotColor = COLOR_PROGRESS;
            icon = ">>";
        } else {
            icon = "..";
        }

        // Status icon
        gfx->fillRoundRect(10, y, 28, 16, 3, dotColor);
        gfx->setCursor(12, y + 4);
        gfx->setTextColor(COLOR_BG);
        gfx->setTextSize(1);
        gfx->print(icon);

        // Subject
        gfx->setCursor(44, y + 2);
        gfx->setTextColor(COLOR_TEXT);
        gfx->setTextSize(1);
        // Truncate if too long
        char truncated[40];
        strlcpy(truncated, tasks[i].subject, sizeof(truncated));
        gfx->print(truncated);

        y += 24;
    }
}

void drawInfoScreen() {
    int y = 58;

    gfx->setCursor(20, y);
    gfx->setTextColor(COLOR_ACCENT);
    gfx->setTextSize(2);
    gfx->println("Lloyd Pager 3000");
    y += 30;

    gfx->drawFastHLine(20, y, LCD_HOR_RES - 40, COLOR_DIVIDER);
    y += 16;

    gfx->setTextSize(1);
    gfx->setTextColor(COLOR_TEXT);

    gfx->setCursor(20, y);
    gfx->print("Claude Code MQTT Status Display");
    y += 16;

    gfx->setCursor(20, y);
    gfx->setTextColor(COLOR_DIM);
    gfx->print("Waveshare ESP32-S3-Touch-LCD-3.5");
    y += 24;

    // Connection info
    gfx->setCursor(20, y);
    gfx->setTextColor(COLOR_ACCENT);
    gfx->print("Network:");
    y += 14;

    gfx->setCursor(30, y);
    gfx->setTextColor(COLOR_TEXT);
    gfx->printf("WiFi: %s", WiFi.isConnected() ? "Connected" : "Disconnected");
    y += 14;

    gfx->setCursor(30, y);
    gfx->printf("IP: %s", WiFi.localIP().toString().c_str());
    y += 14;

    gfx->setCursor(30, y);
    gfx->printf("RSSI: %d dBm", WiFi.RSSI());
    y += 24;

    gfx->setCursor(20, y);
    gfx->setTextColor(COLOR_ACCENT);
    gfx->print("MQTT:");
    y += 14;

    gfx->setCursor(30, y);
    gfx->setTextColor(COLOR_TEXT);
    gfx->printf("Broker: %s:%d", MQTT_HOST, MQTT_PORT);
    y += 14;

    gfx->setCursor(30, y);
    gfx->printf("Topic: %s", MQTT_TOPIC);
    y += 14;

    gfx->setCursor(30, y);
    gfx->printf("Status: %s", mqtt.connected() ? "Connected" : "Disconnected");
    y += 24;

    gfx->setCursor(20, y);
    gfx->setTextColor(COLOR_ACCENT);
    gfx->print("System:");
    y += 14;

    gfx->setCursor(30, y);
    gfx->setTextColor(COLOR_TEXT);
    gfx->printf("Heap: %d KB free", ESP.getFreeHeap() / 1024);
    y += 14;

    gfx->setCursor(30, y);
    gfx->printf("PSRAM: %d KB free", ESP.getFreePsram() / 1024);
    y += 14;

    gfx->setCursor(30, y);
    gfx->printf("Uptime: %lus", millis() / 1000);
}

// Approval button positions
#define APPROVE_BTN_X  20
#define APPROVE_BTN_Y  340
#define APPROVE_BTN_W  130
#define APPROVE_BTN_H  60
#define DENY_BTN_X     170
#define DENY_BTN_Y     340
#define DENY_BTN_W     130
#define DENY_BTN_H     60

void sendApprovalResponse(const char *decision) {
    JsonDocument doc;
    doc["id"] = approval.id;
    doc["decision"] = decision;
    char buf[256];
    serializeJson(doc, buf, sizeof(buf));
    mqtt.publish("claude/approval/response", buf);
    approval.pending = false;
    currentScreen = previousScreen;
    screenDirty = true;
    Serial.printf("APPROVAL RESPONSE: %s\n", decision);
}

void drawApprovalScreen() {
    // Full-screen takeover — no header/menu, just the approval request
    gfx->fillScreen(COLOR_BG);

    // Warning banner
    uint16_t warnColor = gfx->color565(245, 158, 11); // amber
    gfx->fillRect(0, 0, LCD_HOR_RES, 50, warnColor);
    gfx->setCursor(30, 14);
    gfx->setTextColor(COLOR_BG);
    gfx->setTextSize(2);
    gfx->print("APPROVAL NEEDED");

    int y = 60;

    // Tool badge
    gfx->fillRoundRect(20, y, 100, 28, 6, COLOR_HEADER);
    gfx->setCursor(28, y + 6);
    gfx->setTextColor(0xFFFF);
    gfx->setTextSize(2);
    gfx->print(approval.tool);
    y += 40;

    // Summary — what it wants to do (large, readable)
    gfx->setCursor(20, y);
    gfx->setTextColor(COLOR_TEXT);
    gfx->setTextSize(2);

    // Word-wrap summary at ~24 chars per line at size 2
    const char *sum = approval.summary;
    int sumLen = strlen(sum);
    int sumCpl = 24;
    for (int pos = 0; pos < sumLen && y < 180; pos += sumCpl) {
        char line[26];
        int len = sumLen - pos;
        if (len > sumCpl) len = sumCpl;
        memcpy(line, sum + pos, len);
        line[len] = '\0';
        gfx->setCursor(20, y);
        gfx->print(line);
        y += 22;
    }

    y += 6;
    gfx->drawFastHLine(20, y, LCD_HOR_RES - 40, COLOR_DIVIDER);
    y += 10;

    // Detail — the actual command/path (smaller, dimmer)
    gfx->setCursor(20, y);
    gfx->setTextColor(COLOR_ACCENT);
    gfx->setTextSize(1);
    gfx->print("Detail:");
    y += 14;

    gfx->setTextColor(COLOR_DIM);
    gfx->setTextSize(1);

    const char *det = approval.detail;
    int detLen = strlen(det);
    int detCpl = 48;
    for (int pos = 0; pos < detLen && y < APPROVE_BTN_Y - 10; pos += detCpl) {
        char line[50];
        int len = detLen - pos;
        if (len > detCpl) len = detCpl;
        memcpy(line, det + pos, len);
        line[len] = '\0';
        gfx->setCursor(20, y);
        gfx->print(line);
        y += 12;
    }

    // Approve button
    gfx->fillRoundRect(APPROVE_BTN_X, APPROVE_BTN_Y, APPROVE_BTN_W, APPROVE_BTN_H, 10, COLOR_DONE);
    gfx->setCursor(APPROVE_BTN_X + 18, APPROVE_BTN_Y + 20);
    gfx->setTextColor(COLOR_BG);
    gfx->setTextSize(2);
    gfx->print("APPROVE");

    // Deny button
    uint16_t denyColor = gfx->color565(239, 68, 68); // red
    gfx->fillRoundRect(DENY_BTN_X, DENY_BTN_Y, DENY_BTN_W, DENY_BTN_H, 10, denyColor);
    gfx->setCursor(DENY_BTN_X + 30, DENY_BTN_Y + 20);
    gfx->setTextColor(0xFFFF);
    gfx->setTextSize(2);
    gfx->print("DENY");
}

void drawFullScreen() {
    if (currentScreen == SCREEN_APPROVAL) {
        drawApprovalScreen();
        screenDirty = false;
        return;
    }

    gfx->fillScreen(COLOR_BG);
    drawHeader();

    switch (currentScreen) {
        case SCREEN_STATUS: drawStatusScreen(); break;
        case SCREEN_TASKS:  drawTasksScreen();  break;
        case SCREEN_INFO:   drawInfoScreen();   break;
        default: break;
    }

    drawMenuBar();
    screenDirty = false;
}

void drawSplash() {
    gfx->fillScreen(COLOR_BG);

    gfx->setCursor(30, 160);
    gfx->setTextColor(COLOR_HEADER);
    gfx->setTextSize(3);
    gfx->println("Lloyd");
    gfx->setCursor(30, 195);
    gfx->println("Pager 3000");

    gfx->setCursor(30, 250);
    gfx->setTextColor(COLOR_DIM);
    gfx->setTextSize(1);
    gfx->println("Claude Code Status Display");
    gfx->setCursor(30, 266);
    gfx->println("MQTT Edition");

    delay(2000);
}

void handleTouch() {
    int16_t tx[1], ty[1];
    uint8_t touched = touch.getPoint(tx, ty, 1);
    if (!touched) return;

    int x = tx[0];
    int y = ty[0];
    Serial.printf("Touch: x=%d y=%d\n", x, y);

    // Handle approval screen buttons
    if (currentScreen == SCREEN_APPROVAL && approval.pending) {
        if (x >= APPROVE_BTN_X && x <= APPROVE_BTN_X + APPROVE_BTN_W &&
            y >= APPROVE_BTN_Y && y <= APPROVE_BTN_Y + APPROVE_BTN_H) {
            sendApprovalResponse("approve");
            delay(300);
            return;
        }
        if (x >= DENY_BTN_X && x <= DENY_BTN_X + DENY_BTN_W &&
            y >= DENY_BTN_Y && y <= DENY_BTN_Y + DENY_BTN_H) {
            sendApprovalResponse("deny");
            delay(300);
            return;
        }
        delay(200);
        return;
    }

    // Check menu bar taps
    if (y >= MENU_Y) {
        Screen prev = currentScreen;
        if (x < MENU_BTN_W) {
            currentScreen = SCREEN_STATUS;
        } else if (x < MENU_BTN_W * 2) {
            currentScreen = SCREEN_TASKS;
        } else {
            currentScreen = SCREEN_INFO;
        }
        if (currentScreen != prev) {
            screenDirty = true;
        }
    }

    // Debounce
    delay(200);
}

void setup() {
    Serial.begin(115200);

    // Init I2C and IO expander
    Wire.begin(I2C_SDA, I2C_SCL);
    tca.begin();
    tca.pinMode1(TCA_LCD_RST, OUTPUT);
    lcd_reset();

    // Init display
    if (!gfx->begin()) {
        Serial.println("Display init failed!");
        while (1) delay(1000);
    }

    // Backlight on
    pinMode(LCD_BL, OUTPUT);
    digitalWrite(LCD_BL, HIGH);

    // Init touch
    if (!touch.begin(Wire, FT6X36_SLAVE_ADDRESS)) {
        Serial.println("Touch init failed - continuing without touch");
    }

    // Splash screen
    drawSplash();

    // Connect WiFi
    connectWifi();

    // Setup MQTT
    mqtt.setServer(MQTT_HOST, MQTT_PORT);
    mqtt.setCallback(onMqttMessage);
    mqtt.setBufferSize(2048);

    connectMqtt();

    // Draw initial screen
    screenDirty = true;
}

void loop() {
    // Reconnect WiFi if needed
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("WiFi lost, reconnecting...");
        WiFi.reconnect();
        delay(1000);
        return;
    }

    // Reconnect MQTT if needed
    if (!mqtt.connected()) {
        connectMqtt();
    }
    mqtt.loop();

    // Handle touch input
    handleTouch();

    // Redraw if needed
    if (screenDirty || newData) {
        drawFullScreen();
        newData = false;
    }

    delay(10);
}
