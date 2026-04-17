//--------------------------------------------------------------------
// ***** Description   : main.cpp
// ***** Created on    : 3/1/2024
// ***** Copyright (c) : 2024 INFINIA
// ***** Notes         :
//--------------------------------------------------------------------

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <Infinia.hh>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <esp_console.h>
#include <esp_log.h>
#include <iostream>
#include <vector>

void OnModbusMessage(std::uint8_t slave_id, std::string_view msg);

// ============================================================
// RS-485 LED Display constants & helpers
// 0-indexed API Slot IDs (used for sending messages and configuring Modbus
// framework)
static constexpr std::uint8_t DISPLAY_SLOT{0};   // Slot 1
static constexpr std::uint8_t LED_INOUT_SLOT{1}; // Slot 2
static constexpr std::uint8_t BUTTON_1_SLOT{6};  // Slot 7
static constexpr std::uint8_t BUTTON_2_SLOT{7};  // Slot 8

// 1-indexed Hardware Modbus IDs (used for reading incoming packets in
// OnModbusMessage)
static constexpr std::uint8_t DISPLAY_HW_ID{DISPLAY_SLOT + 1};     // 1
static constexpr std::uint8_t LED_INOUT_HW_ID{LED_INOUT_SLOT + 1}; // 2
static constexpr std::uint8_t BUTTON_1_HW_ID{BUTTON_1_SLOT + 1};   // 7
static constexpr std::uint8_t BUTTON_2_HW_ID{BUTTON_2_SLOT + 1};   // 8
static constexpr std::uint8_t RS485_START_BYTE{0xAA};
static constexpr std::uint8_t RS485_END_BYTE{0x55};
static constexpr std::uint8_t CMD_SEND_TEXT{0x02};
static constexpr std::uint8_t CMD_SEND_COLOR{0x03};
static constexpr std::uint8_t CMD_SEND_SCORE{0x05};

static std::uint32_t g_messageId{1}; // auto-incrementing message_id
static constexpr const char *TAG_DISPLAY = "RS485_DISPLAY";

// --------------- low-level helpers ---------------

/**
 * @brief Convert a byte buffer to its uppercase hex-string representation.
 */
static std::string bytesToHex(const std::uint8_t *buf, std::size_t len) {
  static constexpr char HEX[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(len * 2);
  for (std::size_t i = 0; i < len; ++i) {
    out += HEX[(buf[i] >> 4) & 0x0F];
    out += HEX[buf[i] & 0x0F];
  }
  return out;
}

/**
 * @brief Build the LED display binary packet and return it as a hex string.
 *
 * Packet: [0xAA] [DeviceID] [Length] [CMD] [Data...] [Checksum] [0x55]
 * Checksum = DeviceID XOR Length XOR CMD XOR all data bytes
 */
static std::string
buildDisplayPacketHex(std::uint8_t deviceId, std::uint8_t cmd,
                      const std::vector<std::uint8_t> &data) {
  std::uint8_t lenByte =
      static_cast<std::uint8_t>(1 + data.size()); // CMD + data
  std::uint8_t cs = deviceId ^ lenByte ^ cmd;
  for (auto b : data) {
    cs ^= b;
  }

  std::vector<std::uint8_t> pkt;
  pkt.reserve(4 + data.size() + 2);
  pkt.push_back(RS485_START_BYTE);
  pkt.push_back(deviceId);
  pkt.push_back(lenByte);
  pkt.push_back(cmd);
  pkt.insert(pkt.end(), data.begin(), data.end());
  pkt.push_back(cs);
  pkt.push_back(RS485_END_BYTE);

  return bytesToHex(pkt.data(), pkt.size());
}

/**
 * @brief Wrap a hex payload in an rs485_send JSON message and send to the G0
 * module.
 */
static void sendRS485Hex(const std::string &hexPayload) {
  std::uint32_t msgId = g_messageId++;

  DynamicJsonDocument doc(512);
  JsonObject meta = doc.createNestedObject("meta");
  meta["subject"] = "rs485_send";
  meta["message_id"] = msgId;
  doc["data"] = hexPayload;

  std::string json;
  serializeJson(doc, json);

  ESP_LOGI(TAG_DISPLAY, "TX [msg:%lu] hex=%s json=%s", (unsigned long)msgId,
           hexPayload.c_str(), json.c_str());
  Infinia.sendMessageToSlave(DISPLAY_SLOT, std::move(json));
}

// --------------- RS-485 bridge configuration ---------------

/**
 * @brief Configure the Modbus Relay Module's USART3 RS-485 port to 9600 8N1
 */
static void configureRS485Bridge() {
  std::uint32_t msgId = g_messageId++;

  DynamicJsonDocument doc(512);
  JsonObject meta = doc.createNestedObject("meta");
  meta["subject"] = "configuration";
  meta["config_type"] = "rs485";
  meta["version"] = 1;
  meta["message_id"] = msgId;

  JsonObject cfg = doc.createNestedObject("config");
  cfg["baudrate"] = 9600;
  cfg["parity"] = "none";
  cfg["stop_bits"] = 1;
  cfg["data_bits"] = 8;

  std::string json;
  serializeJson(doc, json);

  ESP_LOGI(TAG_DISPLAY, "Configuring RS-485 bridge (9600 8N1) [msg:%lu]",
           (unsigned long)msgId);
  Infinia.sendMessageToSlave(DISPLAY_SLOT, std::move(json));
}

// --------------- INOUT Module configuration ---------------

static void initInOutModule(std::uint8_t slaveId) {
  std::uint32_t msgId = g_messageId++;
  DynamicJsonDocument doc(1024);
  JsonObject meta = doc.createNestedObject("meta");
  meta["subject"] = "configuration";
  meta["version"] = 1;
  meta["message_id"] = msgId;

  JsonObject data = doc.createNestedObject("data");
  JsonObject analogInput = data.createNestedObject("analog_input");

  // Pressed: 12V. Not pressed: 0V. Lower boundaries drastically to beat the RC
  // curve delay!
  const char *channels[] = {"channel_1", "channel_2", "channel_3"};
  for (const char *ch : channels) {
    JsonObject chObj = analogInput.createNestedObject(ch);
    chObj["mode"] = "digital";
    chObj["vin_low"] = 1500;  // 1.5V (makes release snappy)
    chObj["vin_high"] = 2500; // 2.5V (makes press register incredibly fast)
    chObj["report_on_change"] = true;
  }

  std::string json;
  serializeJson(doc, json);

  ESP_LOGI("INOUT", "Configuring INOUT Module %d to read buttons [msg:%lu]",
           slaveId, (unsigned long)msgId);
  Infinia.sendMessageToSlave(slaveId, std::move(json));
}

// --------------- LED Pattern / UI State --------------------

static const uint8_t g_led_palette[][3] = {
    {255, 0, 0},    // 0: Red
    {0, 255, 0},    // 1: Green
    {0, 0, 255},    // 2: Blue
    {255, 255, 0},  // 3: Yellow
    {0, 255, 255},  // 4: Cyan
    {255, 0, 255},  // 5: Magenta
    {255, 255, 255} // 6: White
};
static int g_led_color_idx = 1; // Green

// Each LED mode: name, recommended period_ms, whether it uses the color param
struct LedMode {
  const char *name;
  int period_ms;
  bool uses_color;
};

static const LedMode g_led_modes[] = {
    {"solid", 0, true},          //  0
    {"blink", 1000, true},       //  1
    {"knight_rider", 30, true},  //  2
    {"rainbow_wave", 20, false}, //  3
    {"fire", 50, false},         //  4
    {"meteor_rain", 30, true},   //  5
    {"ripple", 40, true},        //  6
    {"noise", 60, true},         //  7
    {"breathe", 5, true},        //  8
    {"police", 100, false},      //  9
    {"bounce", 40, true},        // 10
    {"twinkle", 80, true},       // 11
    {"comet", 25, true},         // 12
    {"theater_chase", 80, true}, // 13
    {"off", 0, false},           // 14
};
static constexpr int NUM_LED_MODES =
    sizeof(g_led_modes) / sizeof(g_led_modes[0]);
static int g_led_mode_idx = 0; // solid

static int g_screen_color_idx = 0; // Screen color cycle

static int g_display_score = 0;
static int g_display_hearts = 0;

static void sendLedPattern(int modeIdx, const uint8_t *rgb) {
  const LedMode &mode = g_led_modes[modeIdx];
  std::uint32_t msgId = g_messageId++;
  DynamicJsonDocument doc(1024);
  JsonObject meta = doc.createNestedObject("meta");
  meta["subject"] = "configuration";
  meta["version"] = 1;
  meta["message_id"] = msgId;

  JsonObject data = doc.createNestedObject("data");
  JsonObject led = data.createNestedObject("led");

  led["led_count"] = 24;
  led["brightness"] = 64;

  if (strcmp(mode.name, "off") == 0) {
    // "off" = solid black
    led["type"] = "solid";
    JsonArray color = led.createNestedArray("color");
    color.add(0);
    color.add(0);
    color.add(0);
  } else {
    led["type"] = mode.name;
    if (mode.period_ms > 0) {
      led["period_ms"] = mode.period_ms;
    }
    if (mode.uses_color) {
      JsonArray color = led.createNestedArray("color");
      color.add(rgb[0]);
      color.add(rgb[1]);
      color.add(rgb[2]);
    }
  }

  std::string json;
  serializeJson(doc, json);

  ESP_LOGI("INOUT", "LED pattern '%s' [msg:%lu]", mode.name,
           (unsigned long)msgId);
  Infinia.sendMessageToSlave(LED_INOUT_SLOT, std::move(json));
}

// --------------- high-level display commands ---------------

static void sendDisplayText(std::uint8_t deviceId, std::uint8_t panel,
                            const std::string &text) {
  std::vector<std::uint8_t> data;
  data.reserve(1 + text.size());
  data.push_back(panel);
  for (char c : text) {
    data.push_back(static_cast<std::uint8_t>(c));
  }

  std::string hex = buildDisplayPacketHex(deviceId, CMD_SEND_TEXT, data);
  sendRS485Hex(hex);
}

static void sendDisplayColor(std::uint8_t deviceId, std::uint8_t panel,
                             std::uint8_t colorIndex) {
  std::vector<std::uint8_t> data = {panel, colorIndex};
  std::string hex = buildDisplayPacketHex(deviceId, CMD_SEND_COLOR, data);
  sendRS485Hex(hex);
}

static void sendDisplayScore(std::uint8_t deviceId, std::uint16_t score,
                             std::uint8_t heart) {
  std::uint8_t msb = (score >> 8) & 0xFF;
  std::uint8_t lsb = score & 0xFF;
  std::vector<std::uint8_t> data = {msb, lsb, heart};
  std::string hex = buildDisplayPacketHex(deviceId, CMD_SEND_SCORE, data);
  sendRS485Hex(hex);
}

static void clearDisplay(std::uint8_t deviceId, std::uint8_t panel) {
  sendDisplayText(deviceId, panel, "    ");
}

// --------------- ESP Console Commands ---------------

static int cmd_led_text(int argc, char **argv) {
  if (argc < 4) {
    printf("Usage: led_text <device_id> <panel_id> <text...>\n");
    return 0;
  }
  int deviceIdParam = atoi(argv[1]);
  int panelParam = atoi(argv[2]);
  std::string text = argv[3];
  for (int i = 4; i < argc; i++) {
    text += " ";
    text += argv[i];
  }

  int startDev = (deviceIdParam == 0) ? 1 : deviceIdParam;
  int endDev = (deviceIdParam == 0) ? 2 : deviceIdParam;
  int startPanel = (panelParam == 0) ? 1 : panelParam;
  int endPanel = (panelParam == 0) ? 2 : panelParam;

  for (int d = startDev; d <= endDev; d++) {
    for (int p = startPanel; p <= endPanel; p++) {
      ESP_LOGI(TAG_DISPLAY, "Sending Text to Device %d, Panel %d: \"%s\"", d, p,
               text.c_str());
      sendDisplayText(d, p, text);
      vTaskDelay(pdMS_TO_TICKS(50));
    }
  }
  return 0;
}

static int cmd_led_color(int argc, char **argv) {
  if (argc < 4) {
    printf("Usage: led_color <device_id> <panel_id> <color_index (0-6)>\n");
    return 0;
  }
  int deviceIdParam = atoi(argv[1]);
  int panelParam = atoi(argv[2]);
  int color = atoi(argv[3]);

  int startDev = (deviceIdParam == 0) ? 1 : deviceIdParam;
  int endDev = (deviceIdParam == 0) ? 2 : deviceIdParam;
  int startPanel = (panelParam == 0) ? 1 : panelParam;
  int endPanel = (panelParam == 0) ? 2 : panelParam;

  for (int d = startDev; d <= endDev; d++) {
    for (int p = startPanel; p <= endPanel; p++) {
      ESP_LOGI(TAG_DISPLAY, "Sending Color %d to Device %d, Panel %d", color, d,
               p);
      sendDisplayColor(d, p, color);
      vTaskDelay(pdMS_TO_TICKS(50));
    }
  }
  return 0;
}

static int cmd_led_score(int argc, char **argv) {
  if (argc < 4) {
    printf("Usage: led_score <device_id> <score> <heart>\n");
    return 0;
  }
  int deviceIdParam = atoi(argv[1]);
  int score = atoi(argv[2]);
  int heart = atoi(argv[3]);

  int startDev = (deviceIdParam == 0) ? 1 : deviceIdParam;
  int endDev = (deviceIdParam == 0) ? 2 : deviceIdParam;

  for (int d = startDev; d <= endDev; d++) {
    ESP_LOGI(TAG_DISPLAY, "Sending Score %d, Heart %d to Device %d", score,
             heart, d);
    sendDisplayScore(d, score, heart);
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  return 0;
}

static int cmd_led_clear(int argc, char **argv) {
  if (argc < 3) {
    printf("Usage: led_clear <device_id> <panel_id>\n");
    return 0;
  }
  int deviceIdParam = atoi(argv[1]);
  int panelParam = atoi(argv[2]);

  int startDev = (deviceIdParam == 0) ? 1 : deviceIdParam;
  int endDev = (deviceIdParam == 0) ? 2 : deviceIdParam;
  int startPanel = (panelParam == 0) ? 1 : panelParam;
  int endPanel = (panelParam == 0) ? 2 : panelParam;

  if (deviceIdParam == 0) {
    g_display_score = 0;
    g_display_hearts = 0;
  }

  for (int d = startDev; d <= endDev; d++) {
    sendDisplayScore(d, 0, 0); // push 0s to the display score
    vTaskDelay(pdMS_TO_TICKS(50));
    for (int p = startPanel; p <= endPanel; p++) {
      ESP_LOGI(TAG_DISPLAY, "Clearing Device %d, Panel %d", d, p);
      clearDisplay(d, p);
      vTaskDelay(pdMS_TO_TICKS(50));
    }
  }
  return 0;
}

static int cmd_led_init(int argc, char **argv) {
  printf("Sending RS-485 bridge configuration to G0 (9600 8N1)...\n");
  configureRS485Bridge();
  return 0;
}

static int cmd_inout_init(int argc, char **argv) {
  printf("Initializing INOUT modules...\n");
  initInOutModule(BUTTON_1_SLOT);
  vTaskDelay(pdMS_TO_TICKS(100));
  initInOutModule(BUTTON_2_SLOT);
  return 0;
}

static int cmd_led_pattern(int argc, char **argv) {
  if (argc < 2) {
    printf("Usage: led_pattern <type>\n");
    printf("Types:");
    for (int i = 0; i < NUM_LED_MODES; i++) {
      printf(" %s", g_led_modes[i].name);
    }
    printf("\n");
    return 1;
  }

  const char *pattern = argv[1];
  int found = -1;
  for (int i = 0; i < NUM_LED_MODES; i++) {
    if (strcmp(pattern, g_led_modes[i].name) == 0) {
      found = i;
      break;
    }
  }
  if (found < 0) {
    printf("Unknown pattern type. Available:");
    for (int i = 0; i < NUM_LED_MODES; i++) {
      printf(" %s", g_led_modes[i].name);
    }
    printf("\n");
    return 1;
  }

  g_led_mode_idx = found;
  printf("Sending '%s' LED pattern to INOUT Module Slot 1...\n",
         g_led_modes[found].name);
  sendLedPattern(g_led_mode_idx, g_led_palette[g_led_color_idx]);
  return 0;
}

static int cmd_inout_pwm(int argc, char **argv) {
  if (argc < 3) {
    printf("Usage: inout_pwm <channel 1-4> <duty_cycle> [frequency_hz]\n");
    return 0;
  }
  int channel = atoi(argv[1]);
  double duty = atof(argv[2]);
  int freq = 50;
  if (argc >= 4) {
    freq = atoi(argv[3]);
  }

  std::uint32_t msgId = g_messageId++;
  DynamicJsonDocument doc(512);
  JsonObject meta = doc.createNestedObject("meta");
  meta["subject"] = "configuration";
  meta["version"] = 1;
  meta["message_id"] = msgId;

  JsonObject data = doc.createNestedObject("data");
  JsonObject ls = data.createNestedObject("level_shifter");
  std::string chName = "channel_" + std::to_string(channel);
  JsonObject chObj = ls.createNestedObject(chName);

  chObj["mode"] = "pwm";
  chObj["frequency"] = freq;
  chObj["duty_cycle"] = duty;

  std::string json;
  serializeJson(doc, json);

  printf("Sending PWM command to INOUT slot %d, channel %d (%.2f%%, %dHz)...\n",
         LED_INOUT_SLOT, channel, duty, freq);
  Infinia.sendMessageToSlave(LED_INOUT_SLOT, std::move(json));

  return 0;
}

static int cmd_servo(int argc, char **argv) {
  if (argc < 2) {
    printf("Usage: servo <angle 0-180> [channel 1-4]\n");
    return 0;
  }
  int angle = atoi(argv[1]);
  if (angle < 0)
    angle = 0;
  if (angle > 180)
    angle = 180;

  int channel = 1;
  if (argc >= 3) {
    channel = atoi(argv[2]);
  }

  // SG90 from diagram: 0.5ms = 0°, 2.5ms = 180°
  // pulse_ms = 0.5 + (angle / 180.0) * 2.0
  // duty_cycle = (pulse_ms / 20.0) * 100.0 = pulse_ms * 5.0
  double pulse_ms = 0.5 + (angle / 180.0) * 2.0;
  double duty_cycle = pulse_ms * 5.0;

  printf("Setting Servo on INOUT slot %d, Channel %d to %d degrees (%.2f%% "
         "duty cycle, %.2fms pulse)...\n",
         LED_INOUT_SLOT, channel, angle, duty_cycle, pulse_ms);

  std::uint32_t msgId = g_messageId++;
  DynamicJsonDocument doc(512);
  JsonObject meta = doc.createNestedObject("meta");
  meta["subject"] = "configuration";
  meta["version"] = 1;
  meta["message_id"] = msgId;

  JsonObject data = doc.createNestedObject("data");
  JsonObject ls = data.createNestedObject("level_shifter");
  std::string chName = "channel_" + std::to_string(channel);
  JsonObject chObj = ls.createNestedObject(chName);

  chObj["mode"] = "pwm";
  chObj["frequency"] = 50;
  chObj["duty_cycle"] = duty_cycle;

  std::string json;
  serializeJson(doc, json);

  Infinia.sendMessageToSlave(LED_INOUT_SLOT, std::move(json));

  return 0;
}

// Send raw hex bytes through the RS-485 bridge (for debugging)
static int cmd_led_rawhex(int argc, char **argv) {
  if (argc < 2) {
    printf("Usage: led_rawhex <hex_string>\n");
    printf("Example: led_rawhex AA0106020120202020E755\n");
    return 0;
  }
  std::string hex = argv[1];
  printf("Sending raw hex to RS-485: %s (%d bytes)\n", hex.c_str(),
         (int)hex.size() / 2);
  sendRS485Hex(hex);
  return 0;
}

// Sweep device IDs 0-5 to find which one the display responds to
static int cmd_led_devtest(int argc, char **argv) {
  printf("\n=== Device ID Sweep (sending 'TEST' to panel 1) ===\n");
  for (int devId = 0; devId <= 5; devId++) {
    printf("Trying Device ID %d...\n", devId);
    sendDisplayText(devId, 1, "TEST");
    vTaskDelay(pdMS_TO_TICKS(500)); // pause so display has time
  }
  printf("Done. Did you see anything on the display?\n");
  return 0;
}

static bool g_scan_found = false;
static void OnModbusScan(std::uint8_t slave_id, std::string_view msg) {
  if (msg.find("configuration_ack") != std::string_view::npos) {
    g_scan_found = true;
  }
}

static int cmd_led_scan(int argc, char **argv) {
  printf("\n=== Scanning for Modbus Relay Module ===\n");
  int ids_to_try[] = {1, 2, 3, 4, 5, 128, 129, 130, 131, 132};

  for (int id : ids_to_try) {
    printf("Pinging Slave ID %d... ", id);
    fflush(stdout);

    // Register temporarily
    Infinia.configureModbusSlave(
        id, inf_sdk_types::ModbusSlaveMcuType::STM32G0B0, OnModbusScan);
    vTaskDelay(pdMS_TO_TICKS(100));

    // Send a harmless config message
    DynamicJsonDocument doc(256);
    JsonObject meta = doc.createNestedObject("meta");
    meta["subject"] = "configuration";
    meta["config_type"] = "rs485";
    meta["version"] = 1;
    meta["message_id"] = 999;
    JsonObject cfg = doc.createNestedObject("config");
    cfg["baudrate"] = 9600;
    cfg["parity"] = "none";
    cfg["stop_bits"] = 1;
    cfg["data_bits"] = 8;
    std::string json;
    serializeJson(doc, json);

    g_scan_found = false;
    Infinia.sendMessageToSlave(id, std::move(json));

    // Wait up to 1 second for ACK
    for (int i = 0; i < 10; i++) {
      vTaskDelay(pdMS_TO_TICKS(100));
      if (g_scan_found)
        break;
    }

    if (g_scan_found) {
      printf("FOUND!\n\n");
      printf(">>> SUCCESS: Relay Module detected at Slave ID %d <<<\n", id);
      printf(
          "Please change 'DISPLAY_SLAVE_ID' at the top of the file to %d!\n\n",
          id);
      return 0;
    } else {
      printf("Timeout\n");
    }
  }

  printf("\nFailed to find module. Make sure it is plugged into the board "
         "correctly and the flexy baseboard has power!\n");
  return 0;
}

static void register_led_console_commands() {
  esp_console_cmd_t txt_cmd = {.command = "led_text",
                               .help = "Send text to LED display panel",
                               .hint = "<device_id> <panel_id> <text>",
                               .func = &cmd_led_text,
                               .argtable = nullptr};
  esp_console_cmd_register(&txt_cmd);

  esp_console_cmd_t color_cmd = {.command = "led_color",
                                 .help = "Change panel color",
                                 .hint = "<device_id> <panel_id> <color_index>",
                                 .func = &cmd_led_color,
                                 .argtable = nullptr};
  esp_console_cmd_register(&color_cmd);

  esp_console_cmd_t score_cmd = {.command = "led_score",
                                 .help = "Update LED score display",
                                 .hint = "<device_id> <score> <heart>",
                                 .func = &cmd_led_score,
                                 .argtable = nullptr};
  esp_console_cmd_register(&score_cmd);

  esp_console_cmd_t clear_cmd = {.command = "led_clear",
                                 .help = "Clear LED display panel",
                                 .hint = "<device_id> <panel_id>",
                                 .func = &cmd_led_clear,
                                 .argtable = nullptr};
  esp_console_cmd_register(&clear_cmd);

  esp_console_cmd_t init_cmd = {
      .command = "led_init",
      .help = "Re-initialize STM32G0 RS-485 bridge (sends configuration)",
      .hint = "",
      .func = &cmd_led_init,
      .argtable = nullptr};
  esp_console_cmd_register(&init_cmd);

  esp_console_cmd_t scan_cmd = {
      .command = "led_scan",
      .help = "Scan Modbus addresses to automatically find the relay module",
      .hint = "",
      .func = &cmd_led_scan,
      .argtable = nullptr};
  esp_console_cmd_register(&scan_cmd);

  esp_console_cmd_t rawhex_cmd = {
      .command = "led_rawhex",
      .help = "Send raw hex string through RS-485 bridge (debug)",
      .hint = "<hex_string>",
      .func = &cmd_led_rawhex,
      .argtable = nullptr};
  esp_console_cmd_register(&rawhex_cmd);

  esp_console_cmd_t devtest_cmd = {
      .command = "led_devtest",
      .help = "Sweep device IDs 0-5 to find the display",
      .hint = "",
      .func = &cmd_led_devtest,
      .argtable = nullptr};
  esp_console_cmd_register(&devtest_cmd);

  esp_console_cmd_t inout_init_cmd = {
      .command = "inout_init",
      .help = "Initialize INOUT modules to read buttons",
      .hint = "",
      .func = &cmd_inout_init,
      .argtable = nullptr};
  esp_console_cmd_register(&inout_init_cmd);

  esp_console_cmd_t led_pattern_cmd = {
      .command = "led_pattern",
      .help = "Start Addressable LED pattern on INOUT slot 1",
      .hint = "<solid|blink|knight_rider>",
      .func = &cmd_led_pattern,
      .argtable = nullptr};
  esp_console_cmd_register(&led_pattern_cmd);

  esp_console_cmd_t inout_pwm_cmd = {
      .command = "inout_pwm",
      .help = "Set raw PWM duty cycle on an INOUT level shifter channel",
      .hint = "<channel 1-4> <duty_cycle> [frequency_hz]",
      .func = &cmd_inout_pwm,
      .argtable = nullptr};
  esp_console_cmd_register(&inout_pwm_cmd);

  esp_console_cmd_t servo_cmd = {
      .command = "servo",
      .help = "Set servo angle (0-180) on an INOUT level shifter channel",
      .hint = "<angle 0-180> [channel 1-4]",
      .func = &cmd_servo,
      .argtable = nullptr};
  esp_console_cmd_register(&servo_cmd);
}

// --------------- Init Task ---------------
// Used to configure the bridge once after boot
extern "C" void LedInitTask(void *arg) {
  vTaskDelay(pdMS_TO_TICKS(5000)); // wait longer for STM32G0 to fully boot
  configureRS485Bridge();
  vTaskDelay(pdMS_TO_TICKS(500));
  initInOutModule(BUTTON_1_SLOT);
  vTaskDelay(pdMS_TO_TICKS(500));
  initInOutModule(BUTTON_2_SLOT);
  vTaskDelete(nullptr);
}

// --------------- Main entry point ---------------

extern "C" void app_main(void) {
  ESP_LOGI("Main", "Main is started.");

#if defined(FW_TITLE) && defined(FW_VERSION)
  InfiniaSDK::instance().setProjectFirmwareTag(FW_TITLE, FW_VERSION);
#endif

  Infinia.configure();

  // Initialize Modbus slave tracking for the STM32G0 Relay module
  Infinia.configureModbusSlave(DISPLAY_SLOT,
                               inf_sdk_types::ModbusSlaveMcuType::STM32G0B0,
                               OnModbusMessage);

  // Initialize tracking for INOUT modules
  Infinia.configureModbusSlave(BUTTON_1_SLOT,
                               inf_sdk_types::ModbusSlaveMcuType::STM32G0B0,
                               OnModbusMessage);
  Infinia.configureModbusSlave(BUTTON_2_SLOT,
                               inf_sdk_types::ModbusSlaveMcuType::STM32G0B0,
                               OnModbusMessage);
  // Slot 1 LEDs tracker
  Infinia.configureModbusSlave(LED_INOUT_SLOT,
                               inf_sdk_types::ModbusSlaveMcuType::STM32G0B0,
                               OnModbusMessage);

  // Register the custom CLI commands
  register_led_console_commands();

  // Run the initialization task (configures bridge params)
  xTaskCreatePinnedToCore(&LedInitTask, "LedInit", 4096, nullptr, 5, nullptr,
                          0);

  // Print helpful guide
  vTaskDelay(pdMS_TO_TICKS(100)); // slight delay so it prints over log noise
  printf("\n=== RS-485 FLEX Y CONSOLE READY ===\n");
  printf("Available commands (type 'help' to see all):\n");
  printf("  led_scan     (find physical Modbus Slave ID)\n");
  printf("  led_init     (re-send RS-485 bridge config)\n");
  printf("  inout_init   (configure INOUT modules for buttons)\n");
  printf("  inout_pwm    <channel 1-4> <duty_cycle> [freq]  (Level shifter "
         "PWM)\n");
  printf(
      "  servo        <angle 0-180> [channel 1-4]        (Drive SG90 servo)\n");
  printf("  led_pattern  <solid|blink|knight_rider>         (WS2812 LED "
         "patterns)\n");
  printf("  led_text     <device_id> <panel_id> <text>      (0 = All)\n");
  printf("  led_color    <device_id> <panel_id> <0-6>       (0 = All)\n");
  printf("  led_score    <device_id> <score> <heart>        (0 = All)\n");
  printf("  led_clear    <device_id> <panel_id>             (0 = All)\n");
  printf("  led_devtest  (sweep device IDs 0-5)\n");
  printf("  led_rawhex   <hex> (send raw bytes)\n");
  printf("===================================\n\n");

  while (true) {
    vTaskDelay(portMAX_DELAY);
  }
}

void OnModbusMessage(std::uint8_t slave_id, std::string_view msg) {
  // We MUST see everything to debug the system
  ESP_LOGI(TAG_DISPLAY, ">>> RAW MODBUS RX (Slave %d): %.*s", slave_id,
           msg.size(), msg.data());

  DynamicJsonDocument doc(512);
  DeserializationError err = deserializeJson(doc, msg.data(), msg.size());
  if (err)
    return;

  const char *subject = doc["meta"]["subject"] | "";

  if (strcmp(subject, "configuration_ack") == 0) {
    const char *status =
        doc["data"]["status"] | doc["meta"]["status"] | "unknown";
    std::uint32_t ackId = doc["meta"]["message_id"] | 0;
    ESP_LOGI(TAG_DISPLAY, "Bridge config ACK [msg:%lu] status: %s",
             (unsigned long)ackId, status);
  } else if (strcmp(subject, "rs485_send_ack") == 0) {
    const char *status =
        doc["data"]["status"] | doc["meta"]["status"] | "unknown";
    std::uint32_t ackId = doc["meta"]["message_id"] | 0;
    ESP_LOGI(TAG_DISPLAY, "RS485 send ACK [msg:%lu] status: %s",
             (unsigned long)ackId, status);
  } else if (strcmp(subject, "rs485_data") == 0) {
    const char *hexData = doc["data"] | "";
    ESP_LOGI(TAG_DISPLAY, "RS485 RX data: %s", hexData);
  } else if (strcmp(subject, "input_report") == 0) {
    JsonObject dataObj = doc["data"];
    if (!dataObj.isNull()) {
      const char *channels[] = {"channel_1", "channel_2", "channel_3"};
      for (int i = 0; i < 3; i++) {
        if (dataObj[channels[i]].containsKey("state")) {
          const char *state = dataObj[channels[i]]["state"];

          int button_num = i + 1;
          if (slave_id == BUTTON_2_HW_ID) {
            button_num += 3;
          }

          if (slave_id == BUTTON_1_HW_ID || slave_id == BUTTON_2_HW_ID) {
            ESP_LOGW("BUTTONS", "--> BUTTON %d (Module %d) state: %s",
                     button_num, slave_id, state);

            // Execute actions only when button is PRESSED ("high")
            if (strcmp(state, "high") == 0) {
              if (button_num == 1) { // Clear all panels
                for (int d = 1; d <= 2; d++) {
                  for (int p = 1; p <= 2; p++) {
                    clearDisplay(d, p);
                  }
                }
              } else if (button_num ==
                         2) { // Cycle panel color for all 4 panels
                g_screen_color_idx = (g_screen_color_idx + 1) % 7;
                for (int d = 1; d <= 2; d++) {
                  for (int p = 1; p <= 2; p++) {
                    sendDisplayColor(d, p, g_screen_color_idx);
                  }
                }
              } else if (button_num == 3) { // "olmus" on screen 1, panel 2
                sendDisplayText(1, 2, "olmus");
              } else if (button_num == 4) { // "nasil" on screen 1, panel 1
                sendDisplayText(1, 1, "nasil");
              } else if (button_num == 5) { // "bey" on screen 2, panel 2
                sendDisplayText(2, 2, "bey");
              } else if (button_num == 6) { // "Tugay" on screen 2, panel 1
                sendDisplayText(2, 1, "Tugay");
              }
            }
          }
        }
      }
    }
  } else if (strcmp(subject, "Module-Restarted") == 0) {
    const char *restart_msg =
        (slave_id == DISPLAY_HW_ID)
            ? "G0 module restarted — reconfiguring RS-485 bridge..."
            : "INOUT module restarted — sending button config...";
    ESP_LOGW(TAG_DISPLAY, "%s", restart_msg);

    if (slave_id == DISPLAY_HW_ID) {
      configureRS485Bridge();
    } else if (slave_id == BUTTON_1_HW_ID) {
      initInOutModule(BUTTON_1_SLOT);
    } else if (slave_id == BUTTON_2_HW_ID) {
      initInOutModule(BUTTON_2_SLOT);
    }
  }
}
