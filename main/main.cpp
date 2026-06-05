//--------------------------------------------------------------------
// ***** Description   : main.cpp
// ***** Created on    : 3/1/2024
// ***** Copyright (c) : 2024 INFINIA
// ***** Notes         :
//--------------------------------------------------------------------

// ============================================================
// Feature Toggles — 1: enable, 0: disable
// ============================================================
#define ENABLE_ZIGBEE_EXAMPLE 0
// ============================================================

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <Infinia.hh>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <esp_console.h>
#include <esp_log.h>
#include <esp_timer.h>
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


// ============================================================
// Simon Says Game State
// ============================================================

enum class GameState {
  MAIN_MENU,     // Not playing, showing title
  SHOW_SEQUENCE, // LED ring playing back colors
  YELLOW_WINDOW, // 500ms window for yellow bonus press
  WAIT_INPUT,    // Waiting for user to repeat sequence
  ROUND_WIN,     // Brief celebration before next round
  ROUND_FAIL,    // Wrong press — show penalty
  GAME_OVER      // All hearts lost
};

enum class GameColor : uint8_t { RED = 0, GREEN = 1, BLUE = 2, YELLOW = 3 };

static const uint8_t g_game_rgb[][3] = {
    {255, 0, 0},  // RED
    {0, 255, 0},  // GREEN
    {0, 0, 255},  // BLUE
    {255, 255, 0} // YELLOW
};

static const uint8_t g_purple_rgb[3] = {180, 0, 255}; // Wrong-press feedback

static volatile GameState g_game_state = GameState::MAIN_MENU;
static std::vector<GameColor> g_sequence; // Current round's full sequence
static int g_seq_show_idx = 0;            // Index during playback
static int g_seq_input_idx =
    0; // Index during user recall (non-yellow items only)
static int g_game_score = 0;
static int g_game_hearts = 4;
static int g_game_level = 1; // Round number (== sequence length)
static volatile bool g_yellow_pressed = false;
static volatile int64_t g_yellow_deadline_us = 0;
static volatile bool g_early_press =
    false; // Color button pressed during sequence playback

// Task notification bits for game task
static constexpr uint32_t NOTIFY_CORRECT_PRESS = (1 << 0);
static constexpr uint32_t NOTIFY_WRONG_PRESS = (1 << 1);
static constexpr uint32_t NOTIFY_GAME_STOP = (1 << 2);
static TaskHandle_t g_game_task_handle = nullptr;

static constexpr const char *TAG_GAME = "SIMON";
static constexpr int STARTING_HEARTS = 4;
static constexpr int POINTS_WRONG = 50;
static constexpr int YELLOW_WINDOW_MS = 1000;
static constexpr int INPUT_TIMEOUT_MS = 10000;
static constexpr int BASE_HOLD_MS = 800;
static constexpr int HOLD_DECREASE_PER_LEVEL = 50;
static constexpr int MIN_HOLD_MS = 300;
static constexpr int GAP_MS = 300;
static constexpr int WIN_ANIM_MS = 2000;
static constexpr int FAIL_ANIM_MS = 1000;

// Build a list of "recall" indices (non-yellow) for the current sequence
static std::vector<int> g_recall_indices;

static void sendLedPattern(int modeIdx, const uint8_t *rgb,
                           int custom_period_ms = -1) {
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
    if (custom_period_ms > 0) {
      led["period_ms"] = custom_period_ms;
    } else if (mode.period_ms > 0) {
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

  ESP_LOGI("INOUT", "LED pattern '%s' [msg:%lu] json: %s", mode.name,
           (unsigned long)msgId, json.c_str());
  Infinia.sendMessageToSlave(LED_INOUT_SLOT, std::move(json));
}

// --------------- Game LED helpers ---------------

/**
 * @brief Set the LED ring to a solid game color.
 */
static void setGameLed(GameColor color) {
  const uint8_t *rgb = g_game_rgb[static_cast<uint8_t>(color)];
  sendLedPattern(0 /* solid */, rgb);
}

/**
 * @brief Turn the LED ring off.
 */
static void setGameLedOff() {
  sendLedPattern(14 /* off */, g_led_palette[0]); // off mode ignores color
}

/**
 * @brief Play purple blink on wrong press.
 */
static void playWrongAnimation() {
  sendLedPattern(1 /* blink */,
                 g_game_rgb[static_cast<uint8_t>(GameColor::RED)],
                 100); // 100ms fast blink red
}

/**
 * @brief Play rainbow wave on round win.
 */
static void playWinAnimation() {
  sendLedPattern(1 /* blink */,
                 g_game_rgb[static_cast<uint8_t>(GameColor::GREEN)],
                 100); // 100ms fast blink green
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

// --------------- Game display helpers ---------------

/**
 * @brief Update the single game display (device 1) with score and hearts.
 */
static void updateGameDisplay() {
  uint16_t scoreVal =
      (g_game_score > 0) ? static_cast<uint16_t>(g_game_score) : 0;
  sendDisplayScore(1, scoreVal, static_cast<uint8_t>(g_game_hearts));
}

/**
 * @brief Show a status message on display 1, panel 1.
 */
static void showGameText(const char *text) { sendDisplayText(1, 1, text); }

/**
 * @brief Compute the hold time for the current level.
 */
static int holdMs() {
  int ms = BASE_HOLD_MS - (g_game_level - 1) * HOLD_DECREASE_PER_LEVEL;
  return (ms < MIN_HOLD_MS) ? MIN_HOLD_MS : ms;
}

static void showMainMenu() {
  g_game_score = 0;
  g_game_hearts = 0;
  sendDisplayScore(1, 0, 0);
  sendDisplayText(1, 1, "SIMON SAYS ");
  clearDisplay(1, 2);
  setGameLedOff();
}

// ============================================================
// Game Task — runs the Simon Says game loop
// ============================================================

extern "C" void GameTask(void *arg) {
  ESP_LOGI(TAG_GAME, "=== SIMON SAYS GAME STARTED ===");

  // Seed random from microsecond timer
  srand((unsigned)esp_timer_get_time());

  g_game_score = 0;
  g_game_hearts = STARTING_HEARTS;
  g_game_level = 1;
  g_sequence.clear();
  g_recall_indices.clear();

  updateGameDisplay();
  showGameText("GO!");
  vTaskDelay(pdMS_TO_TICKS(1500));

  while (g_game_state != GameState::MAIN_MENU && g_game_state != GameState::GAME_OVER) {
    // ── Generate sequence for this round ──
    // Exactly g_game_level RGB colors + exactly 1 yellow inserted at a random
    // position
    g_sequence.clear();
    g_recall_indices.clear();

    // First, generate all RGB colors
    for (int i = 0; i < g_game_level; i++) {
      auto c = static_cast<GameColor>(rand() % 3); // R/G/B only
      g_sequence.push_back(c);
    }

    // Insert yellow only after level 3, with 33% chance per level
    if (g_game_level > 3 && (rand() % 3) == 0) {
      int yellow_pos = rand() % ((int)g_sequence.size() + 1);
      g_sequence.insert(g_sequence.begin() + yellow_pos, GameColor::YELLOW);
    }

    // Build recall_indices (skip yellow)
    g_recall_indices.clear();
    for (int i = 0; i < (int)g_sequence.size(); i++) {
      if (g_sequence[i] != GameColor::YELLOW) {
        g_recall_indices.push_back(i);
      }
    }

    char lvlBuf[16];
    snprintf(lvlBuf, sizeof(lvlBuf), "LV %d", g_game_level);
    showGameText(lvlBuf);
    vTaskDelay(pdMS_TO_TICKS(1000));

    // ── SHOW SEQUENCE ──
    g_game_state = GameState::SHOW_SEQUENCE;
    g_seq_show_idx = 0;

    ESP_LOGI(TAG_GAME, "Showing sequence (total=%d, rgb=%d, hold=%dms)",
             (int)g_sequence.size(), g_game_level, holdMs());

    bool show_aborted = false;
    g_early_press = false; // Reset early-press flag
    for (int i = 0; i < (int)g_sequence.size(); i++) {
      if (g_game_state == GameState::MAIN_MENU || g_game_state == GameState::GAME_OVER) {
        show_aborted = true;
        break;
      }
      if (g_early_press) {
        show_aborted = true;
        break;
      } // Button pressed during sequence

      g_seq_show_idx = i;
      GameColor color = g_sequence[i];

      if (color == GameColor::YELLOW) {
        // Show yellow on LED
        setGameLed(GameColor::YELLOW);

        // Enter yellow bonus window
        g_yellow_pressed = false;
        g_yellow_deadline_us =
            esp_timer_get_time() + (int64_t)YELLOW_WINDOW_MS * 1000;
        g_game_state = GameState::YELLOW_WINDOW;

        ESP_LOGI(TAG_GAME, "YELLOW WINDOW OPEN (1s)");

        // Wait for the window duration
        vTaskDelay(pdMS_TO_TICKS(YELLOW_WINDOW_MS));

        g_game_state = GameState::SHOW_SEQUENCE; // close window

        if (g_yellow_pressed) {
          int yellow_pts = g_game_level * 100;
          g_game_score += yellow_pts;
          // Restore a heart (max 4)
          if (g_game_hearts < STARTING_HEARTS) {
            g_game_hearts++;
            ESP_LOGI(TAG_GAME, "YELLOW BONUS! +%d pts, +1 heart (hearts=%d)",
                     yellow_pts, g_game_hearts);
          } else {
            ESP_LOGI(TAG_GAME, "YELLOW BONUS! +%d pts (hearts already max)",
                     yellow_pts);
          }
          updateGameDisplay();
          char yBuf[8];
          snprintf(yBuf, sizeof(yBuf), "+%d", yellow_pts);
          showGameText(yBuf);
        }

        // Brief gap after yellow
        setGameLedOff();
        vTaskDelay(pdMS_TO_TICKS(GAP_MS));
      } else {
        // Show non-yellow color
        setGameLed(color);
        vTaskDelay(pdMS_TO_TICKS(holdMs()));

        // Gap
        setGameLedOff();
        vTaskDelay(pdMS_TO_TICKS(GAP_MS));
      }
    }

    if (show_aborted) {
      // Check if it was an early button press (not a game stop)
      if (g_early_press && (g_game_state != GameState::MAIN_MENU && g_game_state != GameState::GAME_OVER)) {
        ESP_LOGW(TAG_GAME, "Button pressed during sequence! Round fail.");
        g_early_press = false;
        // Fall through to round fail logic below
        g_game_state = GameState::ROUND_FAIL;
        g_game_hearts--;
        g_game_score -= POINTS_WRONG;
        if (g_game_score < 0)
          g_game_score = 0;

        playWrongAnimation();
        showGameText("EARLY");
        updateGameDisplay();
        vTaskDelay(pdMS_TO_TICKS(FAIL_ANIM_MS));
        setGameLedOff();

        if (g_game_hearts <= 0) {
          g_game_state = GameState::GAME_OVER;
          ESP_LOGW(TAG_GAME, "=== GAME OVER === Final Score: %d", g_game_score);
          showGameText("GAME OVER");
          updateGameDisplay();
          playWrongAnimation();
          vTaskDelay(pdMS_TO_TICKS(3000));
          setGameLedOff();
          break;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
        continue; // Restart same level
      }
      break;
    }

    // ── WAIT FOR INPUT (recall phase) ──
    // User only needs to recall non-yellow colors in order
    if (g_recall_indices.empty()) {
      // Entire sequence was yellow — auto-win this round
      ESP_LOGI(TAG_GAME, "All-yellow round — auto win!");
    } else {
      g_game_state = GameState::WAIT_INPUT;
      g_seq_input_idx = 0;

      char goBuf[16];
      snprintf(goBuf, sizeof(goBuf), "LV%d GO!", g_game_level);
      showGameText(goBuf);

      ESP_LOGI(TAG_GAME, "Waiting for %d button presses...",
               (int)g_recall_indices.size());

      bool round_ok = true;
      bool was_stopped = false;

      while (g_seq_input_idx < (int)g_recall_indices.size()) {
        // Wait for notification from button handler (timeout = 10s)
        uint32_t bits = 0;
        BaseType_t got = xTaskNotifyWait(
            0, NOTIFY_CORRECT_PRESS | NOTIFY_WRONG_PRESS | NOTIFY_GAME_STOP,
            &bits, pdMS_TO_TICKS(INPUT_TIMEOUT_MS));

        if (!got || (bits & NOTIFY_GAME_STOP)) {
          // Timeout or game stopped
          if (bits & NOTIFY_GAME_STOP) {
            was_stopped = true;
          } else {
            ESP_LOGW(TAG_GAME, "Input timeout!");
            showGameText("TIME");
          }
          round_ok = false;
          break;
        }

        if (bits & NOTIFY_WRONG_PRESS) {
          round_ok = false;
          break;
        }

        if (bits & NOTIFY_CORRECT_PRESS) {
          // g_seq_input_idx already advanced by the button handler
          ESP_LOGI(TAG_GAME, "Correct! (%d/%d)", g_seq_input_idx,
                   (int)g_recall_indices.size());
        }
      }

      if (was_stopped)
        break;

      if (!round_ok) {
        // ── ROUND FAIL ──
        g_game_state = GameState::ROUND_FAIL;
        g_game_hearts--;
        g_game_score -= POINTS_WRONG;
        if (g_game_score < 0)
          g_game_score = 0;

        ESP_LOGW(TAG_GAME, "WRONG! Hearts=%d Score=%d", g_game_hearts,
                 g_game_score);

        playWrongAnimation();
        showGameText("WRONG!");
        updateGameDisplay();
        vTaskDelay(pdMS_TO_TICKS(FAIL_ANIM_MS));
        setGameLedOff();

        if (g_game_hearts <= 0) {
          // ── GAME OVER ──
          g_game_state = GameState::GAME_OVER;
          ESP_LOGW(TAG_GAME, "=== GAME OVER === Final Score: %d", g_game_score);
          showGameText("GAME OVER");
          updateGameDisplay();

          // Dramatic off
          playWrongAnimation();
          vTaskDelay(pdMS_TO_TICKS(3000));
          setGameLedOff();

          break;
        }

        // Restart same round length
        vTaskDelay(pdMS_TO_TICKS(1000));
        continue; // re-generate sequence at same g_game_level
      }
    }

    // ── ROUND WIN ──
    if (g_game_state == GameState::MAIN_MENU || g_game_state == GameState::GAME_OVER)
      break;

    g_game_state = GameState::ROUND_WIN;
    int round_pts = g_game_level * 100;
    g_game_score += round_pts;
    ESP_LOGI(TAG_GAME, "Round %d complete! +%d pts, Score=%d", g_game_level,
             round_pts, g_game_score);

    playWinAnimation();
    char winBuf[8];
    snprintf(winBuf, sizeof(winBuf), "+%d", round_pts);
    showGameText(winBuf);
    updateGameDisplay();
    vTaskDelay(pdMS_TO_TICKS(WIN_ANIM_MS));
    setGameLedOff();

    g_game_level++;
    vTaskDelay(pdMS_TO_TICKS(500));
  }

  ESP_LOGI(TAG_GAME, "Game task exiting.");
  setGameLedOff();
  if (g_game_state != GameState::GAME_OVER) {
    g_game_state = GameState::MAIN_MENU;
    showMainMenu();
  }
  g_game_task_handle = nullptr;
  vTaskDelete(nullptr);
}



// --------------- Init Task ---------------
// Used to configure the bridge once after boot
extern "C" void LedInitTask(void *arg) {
  vTaskDelay(pdMS_TO_TICKS(5000)); // wait longer for STM32G0 to fully boot
  configureRS485Bridge();
  vTaskDelay(pdMS_TO_TICKS(500));
  // Button modules (slots 7 & 8)
  initInOutModule(BUTTON_1_SLOT);
  vTaskDelay(pdMS_TO_TICKS(500));
  initInOutModule(BUTTON_2_SLOT);
  vTaskDelay(pdMS_TO_TICKS(500));
  vTaskDelete(nullptr);
}

// --------------- Zigbee Callback ---------------
#if ENABLE_ZIGBEE_EXAMPLE
static void OnZigbeeMessage(const ArduinoJson::JsonObjectConst &doc) {
  const char *deviceName = doc["meta"]["deviceName"] | "unknown";
  const char *msgType = doc["meta"]["messageType"] | "unknown";

  ESP_LOGI("ZIGBEE", "Received message from %s (type: %s)", deviceName,
           msgType);

  JsonObjectConst data = doc["data"];
  if (!data.isNull()) {
    if (data.containsKey("temperature")) {
      float temp = data["temperature"].as<float>();
      ESP_LOGI("ZIGBEE", "-> Temperature: %.2f C", temp);
    }
    if (data.containsKey("humidity")) {
      float hum = data["humidity"].as<float>();
      ESP_LOGI("ZIGBEE", "-> Humidity: %.2f %%", hum);
    }
    if (data.containsKey("battery")) {
      float bat = data["battery"].as<float>();
      ESP_LOGI("ZIGBEE", "-> Battery: %.2f %%", bat);
    }
  }
}
#endif
// --------------- Main entry point ---------------

extern "C" void app_main(void) {
  ESP_LOGI("Main", "Main is started.");

#if defined(FW_TITLE) && defined(FW_VERSION)
  InfiniaSDK::instance().setProjectFirmwareTag(FW_TITLE, FW_VERSION);
#endif

  Infinia.configure();

#if ENABLE_ZIGBEE_EXAMPLE
  // Enable Zigbee with our callback for the temperature sensor
  Infinia.enableZigbee(OnZigbeeMessage);
#endif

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

  // Run the initialization task (configures bridge params)
  xTaskCreatePinnedToCore(&LedInitTask, "LedInit", 4096, nullptr, 5, nullptr,
                          0);

  // Wait a bit and show main menu
  vTaskDelay(pdMS_TO_TICKS(1000));
  showMainMenu();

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

              // ── Button 2: Start game ──
              if (button_num == 2) {
                if (g_game_state == GameState::MAIN_MENU || g_game_state == GameState::GAME_OVER) {
                  if (g_game_task_handle == nullptr) {
                    g_game_state = GameState::SHOW_SEQUENCE;
                    xTaskCreatePinnedToCore(&GameTask, "SimonSays", 8192,
                                            nullptr, 5, &g_game_task_handle, 0);
                    ESP_LOGI(TAG_GAME, "Game started via Button 2");
                  }
                }
              }

              // ── Button 3: Return to Main Menu (Stop/Clear) ──
              else if (button_num == 3) {
                if (g_game_state == GameState::GAME_OVER) {
                  g_game_state = GameState::MAIN_MENU;
                  showMainMenu();
                  ESP_LOGI(TAG_GAME, "Returned to Main Menu from Game Over");
                } else if (g_game_state != GameState::MAIN_MENU) {
                  g_game_state = GameState::MAIN_MENU;
                  if (g_game_task_handle) {
                    xTaskNotify(g_game_task_handle, NOTIFY_GAME_STOP, eSetBits);
                  } else {
                    showMainMenu();
                  }
                  ESP_LOGI(TAG_GAME, "Game stopped via Button 3");
                }
              }

              // ── GAME MODE ──
              else if (g_game_state != GameState::MAIN_MENU && g_game_state != GameState::GAME_OVER) {

                // Button 1: Yellow bonus press during YELLOW_WINDOW
                if (button_num == 1) {
                  if (g_game_state == GameState::YELLOW_WINDOW) {
                    int64_t now_us = esp_timer_get_time();
                    if (now_us <= g_yellow_deadline_us) {
                      g_yellow_pressed = true;
                      ESP_LOGI(TAG_GAME, "Yellow bonus pressed (btn 1)!");
                    } else {
                      ESP_LOGW(TAG_GAME, "Yellow press too late (btn 1)");
                    }
                  }
                }

                // Color buttons (4=Green, 5=Red, 6=Blue)
                else if (button_num >= 4 && button_num <= 6) {
                  // If sequence is still playing, it's an early press = fail
                  if (g_game_state == GameState::SHOW_SEQUENCE) {
                    g_early_press = true;
                    ESP_LOGW(TAG_GAME, "Early press during sequence (btn %d)!",
                             button_num);
                  }
                  // During WAIT_INPUT, normal color matching
                  else if (g_game_state == GameState::WAIT_INPUT) {
                    // Map button → GameColor
                    GameColor pressed;
                    if (button_num == 4)
                      pressed = GameColor::GREEN;
                    else if (button_num == 5)
                      pressed = GameColor::RED;
                    else
                      pressed = GameColor::BLUE; // button 6

                    // What color is expected?
                    int recall_pos = g_seq_input_idx;
                    if (recall_pos < (int)g_recall_indices.size()) {
                      int seq_idx = g_recall_indices[recall_pos];
                      GameColor expected = g_sequence[seq_idx];

                      if (pressed == expected) {
                        g_game_score += 50;
                        g_seq_input_idx++;
                        ESP_LOGI(TAG_GAME,
                                 "CORRECT (btn%d) +50 pts score=%d (%d/%d)",
                                 button_num, g_game_score, g_seq_input_idx,
                                 (int)g_recall_indices.size());
                        updateGameDisplay();

                        // Brief color flash feedback
                        setGameLed(pressed);
                        vTaskDelay(pdMS_TO_TICKS(150));
                        setGameLedOff();

                        if (g_game_task_handle) {
                          xTaskNotify(g_game_task_handle, NOTIFY_CORRECT_PRESS,
                                      eSetBits);
                        }
                      } else {
                        ESP_LOGW(TAG_GAME,
                                 "WRONG (btn%d) expected color %d got %d",
                                 button_num, (int)expected, (int)pressed);
                        if (g_game_task_handle) {
                          xTaskNotify(g_game_task_handle, NOTIFY_WRONG_PRESS,
                                      eSetBits);
                        }
                      }
                    }
                  } // end WAIT_INPUT
                } // end color buttons (4-6)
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
      // configureRS485Bridge();
    } else if (slave_id == BUTTON_1_HW_ID) {
      // initInOutModule(BUTTON_1_SLOT);
    } else if (slave_id == BUTTON_2_HW_ID) {
      // initInOutModule(BUTTON_2_SLOT);
    }
  }
}
