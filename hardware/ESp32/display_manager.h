#ifndef ECHOSPHERE_DISPLAY_MANAGER_H
#define ECHOSPHERE_DISPLAY_MANAGER_H

#include "config.h"
#include "arduino_compat.h"
#if defined(ARDUINO)
#include <Wire.h>
#include <Adafruit_GFX.h>
#endif

// ============================================================================
// 1.3" OLED (128x64 I2C, SH1106) & Status LED Subsystem
// One colour: everything is drawn into a 1-bit canvas, and only the 8-pixel
// rows (pages) that changed are sent to the panel over I2C.
// Safe Pin Mapping (< 32): SDA=23, SCL=18
// ============================================================================

#define OLED_PAGES (OLED_HEIGHT / 8)
#define OLED_TEXT_COLS 21       // 6x8 font on 128 px
#define OLED_LINE_PITCH 9
#define OLED_HEADER_HEIGHT 10
#define OLED_EQ_HEIGHT 8        // Equalizer lives in the bottom page only (one page per frame)
#define OLED_EQ_FRAME_MS 120    // At most ~8 equalizer frames per second on the I2C bus

#define MAX_DAILY_NOTICES 10

// Notice Data Structure
struct DisplayNotice {
  int id = 0;
  String title = "";
  String summary = "";
  String priority = "NORMAL";
  String department = "College-Wide";
  String category = "Notice";
};

enum DisplayState {
  STATE_BOOTING,
  STATE_CONNECTING_WIFI,
  STATE_REGISTERING,
  STATE_IDLE_DAILY_NOTICES,
  STATE_PLAYING_ANNOUNCEMENT
};

class DisplayManager {
private:
  GFXcanvas1 canvas;
  uint8_t sentPages[OLED_PAGES][OLED_WIDTH];  // What the panel currently shows
  bool isDisplayReady = false;
  uint8_t oledAddress = OLED_I2C_ADDR;
  uint8_t flushFailures = 0;
  DisplayState currentState = STATE_BOOTING;

  // Active playing notice data
  DisplayNotice activeNotice;
  bool isNoticeActive = false;
  unsigned long playbackStartTime = 0;
  int playbackDurationSeconds = 15;

  // Daily notices list (fixed array for zero heap fragmentation)
  DisplayNotice dailyNotices[MAX_DAILY_NOTICES];
  int dailyNoticesCount = 0;
  int currentDailyNoticeIndex = 0;
  int currentDailyNoticePage = 0;
  unsigned long lastDailyRotateTime = 0;

  // Audio equalizer animation tracking
  int animFrame = 0;
  unsigned long lastAnimTime = 0;

  // Heartbeat LED flash tracking (GPIO 22)
  unsigned long heartbeatLedOffTime = 0;
  bool isHeartbeatLedOn = false;

  // Emergency flash tracking (GPIO 21)
  unsigned long lastEmergencyToggleTime = 0;
  bool emergencyLedState = false;

  // Screen redraw optimization flag (prevents repeated redrawing)
  bool isScreenRendered = false;

  // Broadcast auto-paging tracking
  int currentBroadcastPage = 0;
  unsigned long lastBroadcastPageTime = 0;

public:
  // --------------------------------------------------------------------------
  // --------------------------------------------------------------------------
  // Helper: Case-insensitive prefix matcher (zero heap allocations)
  // --------------------------------------------------------------------------
  static bool startsWithIgnoreCase(const String& str, const char* prefix, unsigned int pLen) {
    if (str.length() < pLen) return false;
    for (unsigned int i = 0; i < pLen; i++) {
      char c1 = str.charAt(i);
      char c2 = prefix[i];
      if (c1 >= 'a' && c1 <= 'z') c1 -= 32;
      if (c2 >= 'a' && c2 <= 'z') c2 -= 32;
      if (c1 != c2) return false;
    }
    return true;
  }

  // --------------------------------------------------------------------------
  // Helper: Sanitize title and notice text (removes markdown and redundant prefixes)
  // --------------------------------------------------------------------------
  static String sanitizeTitleText(const String& raw) {
    // 1. Strip markdown formatting symbols (*, _, #, `)
    String clean = "";
    for (unsigned int i = 0; i < raw.length(); i++) {
      char c = raw.charAt(i);
      if (c != '*' && c != '_' && c != '#' && c != '`') {
        clean += c;
      }
    }
    clean.trim();

    // 2. Strip repetitive institutional notice/circular prefixes
    bool stripped = true;
    while (stripped && clean.length() > 0) {
      stripped = false;
      if (startsWithIgnoreCase(clean, "OFFICIAL CIRCULAR:", 18)) { clean = clean.substring(18); stripped = true; }
      else if (startsWithIgnoreCase(clean, "CIRCULAR:", 9)) { clean = clean.substring(9); stripped = true; }
      else if (startsWithIgnoreCase(clean, "OFFICIAL NOTICE:", 16)) { clean = clean.substring(16); stripped = true; }
      else if (startsWithIgnoreCase(clean, "NOTICE:", 7)) { clean = clean.substring(7); stripped = true; }
      else if (startsWithIgnoreCase(clean, "ANNOUNCEMENT:", 13)) { clean = clean.substring(13); stripped = true; }
      else if (startsWithIgnoreCase(clean, "SUMMARY:", 8)) { clean = clean.substring(8); stripped = true; }
      clean.trim();
    }
    return clean.length() > 0 ? clean : raw;
  }

  DisplayManager() : canvas(OLED_WIDTH, OLED_HEIGHT) {}

  void begin() {
    // 1. Initialize safe status LED pins (< 32)
    pinMode(PIN_LED_BROADCAST, OUTPUT);
    pinMode(PIN_LED_ONLINE, OUTPUT);
    pinMode(PIN_LED_ONBOARD, OUTPUT);

    // 2. Initialize I2C & the OLED panel (the firmware runs the same with no panel attached)
    Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL, OLED_I2C_HZ);
    isDisplayReady = probeOled(OLED_I2C_ADDR) || probeOled(OLED_I2C_ADDR == 0x3C ? 0x3D : 0x3C);
    if (isDisplayReady) {
      initPanel();
      Serial.print(F("🖥️ [OLED DISPLAY] 1.3\" OLED (128x64 I2C) ready at 0x"));
      Serial.println(oledAddress, HEX);
    } else {
      Serial.print(F("⚠️ [OLED DISPLAY] No OLED answered on I2C (SDA "));
      Serial.print(PIN_OLED_SDA);
      Serial.print(F(", SCL "));
      Serial.print(PIN_OLED_SCL);
      Serial.println(F("); running without a display"));
    }

    // Splash
    canvas.fillScreen(0);
    drawHeader("ECHOSPHERE");
    printCentered("Smart Speaker", 24);
    printCentered("Starting up...", 40);
    flush(true);
  }

  void setState(DisplayState state) {
    if (state != STATE_PLAYING_ANNOUNCEMENT) {
      isNoticeActive = false;
    }
    if (currentState != state) {
      currentState = state;
      isScreenRendered = false;
      refreshScreen();
    }
  }

  void triggerHeartbeatPulse() {
    // Active heartbeat: Briefly dip Online LED and flash Onboard Blue LED for 100ms
    digitalWrite(PIN_LED_ONLINE, LOW);
    digitalWrite(PIN_LED_ONBOARD, HIGH);
    isHeartbeatLedOn = true;
    heartbeatLedOffTime = millis() + 100;
  }

  void setConnectingWiFi(const String& ssid) {
    if (currentState == STATE_CONNECTING_WIFI && isScreenRendered) return;
    currentState = STATE_CONNECTING_WIFI;

    canvas.fillScreen(0);
    drawHeader("CONNECTING WI-FI");
    canvas.setCursor(0, 14);
    canvas.print(F("Network:"));
    drawWrappedText(ssid, 0, 25, OLED_TEXT_COLS, 2, 0, true);
    canvas.setCursor(0, 52);
    canvas.print(F("Please wait..."));
    flush();
    isScreenRendered = true;
  }

  void setConnectedWiFi(const String& ip) {
    if (currentState == STATE_REGISTERING && isScreenRendered) return;
    currentState = STATE_REGISTERING;

    canvas.fillScreen(0);
    drawHeader("WI-FI CONNECTED");
    canvas.setCursor(0, 16);
    canvas.print(F("IP: "));
    canvas.print(ip);
    canvas.setCursor(0, 34);
    canvas.print(F("Registering with App"));
    flush();
    isScreenRendered = true;
  }

  void setActiveNotice(const DisplayNotice& notice, int durationSec = 15) {
    activeNotice = notice;
    activeNotice.title = sanitizeTitleText(notice.title);
    activeNotice.summary = sanitizeTitleText(notice.summary);
    isNoticeActive = true;
    playbackStartTime = millis();
    playbackDurationSeconds = durationSec > 0 ? durationSec : 15;
    currentState = STATE_PLAYING_ANNOUNCEMENT;
    isScreenRendered = false;
    currentBroadcastPage = 0;
    lastBroadcastPageTime = millis();

    // Broadcasting LED on
    digitalWrite(PIN_LED_BROADCAST, HIGH);
    digitalWrite(PIN_LED_ONBOARD, HIGH);

    printAsciiPlayingBanner(activeNotice);
    refreshScreen();
  }

  void clearActiveNotice() {
    isNoticeActive = false;
    currentBroadcastPage = 0;
    currentState = STATE_IDLE_DAILY_NOTICES;
    isScreenRendered = false;

    // Turn off Broadcasting LED
    digitalWrite(PIN_LED_BROADCAST, LOW);
    digitalWrite(PIN_LED_ONBOARD, LOW);

    Serial.println(F("\n══════════════════════════════════════════════════════════════════════"));
    Serial.println(F("⏹️  [BROADCAST COMPLETE] Display Returning to Daily Campus Notice Screen"));
    Serial.println(F("══════════════════════════════════════════════════════════════════════\n"));

    refreshScreen();
  }

  void clearDailyNotices() {
    dailyNoticesCount = 0;
    currentDailyNoticeIndex = 0;
    currentDailyNoticePage = 0;
    lastDailyRotateTime = millis();
  }

  void finalizeDailyNotices() {
    if (dailyNoticesCount == 0) {
      currentDailyNoticeIndex = 0;
      currentDailyNoticePage = 0;
    } else {
      if (currentDailyNoticeIndex >= dailyNoticesCount) {
        currentDailyNoticeIndex = 0;
      }
      currentDailyNoticePage = 0;
    }
  }

  void addDailyNotice(const DisplayNotice& notice) {
    if (dailyNoticesCount < MAX_DAILY_NOTICES) {
      DisplayNotice cleanN = notice;
      cleanN.title = sanitizeTitleText(notice.title);
      cleanN.summary = sanitizeTitleText(notice.summary);
      dailyNotices[dailyNoticesCount++] = cleanN;
    }
  }

  int getDailyNoticesCount() const { return dailyNoticesCount; }
  bool isBroadcasting() const { return isNoticeActive; }
  bool isRendered() const { return isScreenRendered; }
  DisplayState getState() const { return currentState; }

  // --------------------------------------------------------------------------
  // Subtitle Synchronization: Advances notice text page smoothly in real-time
  // matching audio stream speech progression!
  // --------------------------------------------------------------------------
  void updateSubtitleProgress(float progressRatio) {
    if (!isNoticeActive) return;
    int totalPages = playingTotalPages();
    if (totalPages <= 1) return;

    if (progressRatio < 0.0f) progressRatio = 0.0f;
    if (progressRatio > 1.0f) progressRatio = 1.0f;

    // Calculate exact target page based on speech progress ratio
    int targetPage = (int)(progressRatio * totalPages);
    if (targetPage >= totalPages) targetPage = totalPages - 1;

    if (targetPage != currentBroadcastPage) {
      currentBroadcastPage = targetPage;
      renderPlayingContentCard();
      Serial.print(F("📄 [SUBTITLE SYNC] Speech audio page: "));
      Serial.print(currentBroadcastPage + 1);
      Serial.print(F("/"));
      Serial.print(totalPages);
      Serial.print(F(" (Progress: "));
      Serial.print((int)(progressRatio * 100));
      Serial.println(F("%)"));
    }
  }

  // --------------------------------------------------------------------------
  // Auto-Paging Carousel for Live Broadcast (Used during post-speech dwell)
  // --------------------------------------------------------------------------
  void tickBroadcastCarousel(unsigned long now = 0) {
    if (!isNoticeActive) return;
    if (now == 0) now = millis();
    if (now - lastBroadcastPageTime >= 3500) {
      lastBroadcastPageTime = now;
      int totalPages = playingTotalPages();
      if (totalPages > 1) {
        currentBroadcastPage = (currentBroadcastPage + 1) % totalPages;
        renderPlayingContentCard();
        Serial.print(F("📄 [LCD LIVE CAROUSEL] Rotated notice page: "));
        Serial.print(currentBroadcastPage + 1);
        Serial.print(F("/"));
        Serial.println(totalPages);
      }
    }
  }


  // --------------------------------------------------------------------------
  // Helper: Count total lines needed to word-wrap a given text string
  // --------------------------------------------------------------------------
  int countWrappedLines(const String& str, int maxCharsPerLine) const {
    const char* text = str.c_str();
    int len = 0;
    while (text[len] != '\0') len++;
    if (len == 0) return 0;

    int totalLines = 0;
    int currentPos = 0;

    while (currentPos < len) {
      int endPos = currentPos + maxCharsPerLine;
      if (endPos >= len) {
        endPos = len;
      } else {
        int lastSpace = -1;
        for (int i = endPos; i > currentPos; i--) {
          if (text[i] == ' ') {
            lastSpace = i;
            break;
          }
        }
        if (lastSpace > currentPos) {
          endPos = lastSpace;
        }
      }

      while (currentPos < endPos && text[currentPos] == ' ') {
        currentPos++;
      }

      totalLines++;
      currentPos = endPos;
      while (currentPos < len && text[currentPos] == ' ') {
        currentPos++;
      }
    }
    return totalLines;
  }

  // --------------------------------------------------------------------------
  // Helper: Draw word-wrapped text into the canvas (the caller clears the area).
  // lineOffset pages through long text; when the text runs past maxLines and
  // ellipsis is set, the last line ends in ".." so a cut is never silent.
  // --------------------------------------------------------------------------
  void drawWrappedText(const String& str, int startX, int startY, int maxCharsPerLine, int maxLines, int lineOffset = 0, bool ellipsis = false) {
    canvas.setTextColor(1);
    canvas.setTextSize(1);
    canvas.setTextWrap(false);

    const char* text = str.c_str();
    int len = 0;
    while (text[len] != '\0') len++;

    int totalLineIdx = 0;
    int visibleLine = 0;
    int currentPos = 0;
    int lastLineChars = 0;

    while (currentPos < len && visibleLine < maxLines) {
      // Skip leading spaces or newlines before starting a line
      while (currentPos < len && (text[currentPos] == ' ' || text[currentPos] == '\r' || text[currentPos] == '\n')) {
        currentPos++;
      }
      if (currentPos >= len) break;

      int endPos = currentPos + maxCharsPerLine;
      if (endPos >= len) {
        endPos = len;
      }

      // Check if an explicit newline exists within the current line buffer
      int newlinePos = -1;
      for (int i = currentPos; i < endPos; i++) {
        if (text[i] == '\n' || text[i] == '\r') {
          newlinePos = i;
          break;
        }
      }

      if (newlinePos != -1) {
        endPos = newlinePos;
      } else if (endPos < len) {
        // Find last space before endPos to avoid cutting words
        int lastSpace = -1;
        for (int i = endPos; i > currentPos; i--) {
          if (text[i] == ' ') {
            lastSpace = i;
            break;
          }
        }
        if (lastSpace > currentPos) {
          endPos = lastSpace;
        }
      }

      // If this line is within the current requested page, render it!
      if (totalLineIdx >= lineOffset) {
        lastLineChars = 0;
        canvas.setCursor(startX, startY + (visibleLine * OLED_LINE_PITCH));
        for (int i = currentPos; i < endPos; i++) {
          if (text[i] != '\r' && text[i] != '\n') {
            canvas.print(text[i]);
            lastLineChars++;
          }
        }
        visibleLine++;
      }

      totalLineIdx++;
      currentPos = endPos;
      // Skip spaces or newline characters after word break
      while (currentPos < len && (text[currentPos] == ' ' || text[currentPos] == '\r' || text[currentPos] == '\n')) {
        currentPos++;
      }
    }

    if (ellipsis && currentPos < len && visibleLine > 0) {
      int keep = lastLineChars > maxCharsPerLine - 2 ? maxCharsPerLine - 2 : lastLineChars;
      int x = startX + keep * 6;
      int y = startY + (visibleLine - 1) * OLED_LINE_PITCH;
      canvas.fillRect(x, y, OLED_WIDTH - x, 8, 0);
      canvas.setCursor(x, y);
      canvas.print(F(".."));
    }
  }

  // --------------------------------------------------------------------------
  // Standby Screen (Drawn once when 0 notices exist today)
  // --------------------------------------------------------------------------
  void renderStandbyScreen() {
    canvas.fillScreen(0);
    drawHeader("ECHOSPHERE", "ON");
    canvas.drawRoundRect(0, 13, OLED_WIDTH, 51, 4, 1);
    printCentered("No Active Notices", 20);
    printCentered("Ready for Broadcast", 34);
    printCentered("ONLINE", 49);
    flush();
    isScreenRendered = true;
  }

  // --------------------------------------------------------------------------
  // Main Update Loop (Called frequently from loop())
  // --------------------------------------------------------------------------
  void update() {
    unsigned long now = millis();

    // 1. Manage Heartbeat LED dip duration on GPIO 22 & 2
    if (isHeartbeatLedOn && now >= heartbeatLedOffTime) {
      digitalWrite(PIN_LED_ONLINE, HIGH);
      digitalWrite(PIN_LED_ONBOARD, LOW);
      isHeartbeatLedOn = false;
    }

    // 2. Manage Emergency LED strobe on GPIO 21
    if (isNoticeActive && activeNotice.priority.equalsIgnoreCase("EMERGENCY")) {
      if (now - lastEmergencyToggleTime >= 100) {
        lastEmergencyToggleTime = now;
        emergencyLedState = !emergencyLedState;
        digitalWrite(PIN_LED_BROADCAST, emergencyLedState ? HIGH : LOW);
      }
    }

    // 2c. Autonomous Safety Timeout for Live Broadcast Screen:
    // If notice broadcast has been active for longer than declared duration + 4s buffer,
    // automatically exit the broadcast screen and restore the idle daily notices screen!
    if (isNoticeActive && (now - playbackStartTime >= (playbackDurationSeconds + 4) * 1000UL)) {
      Serial.println(F("⏱️ [DISPLAY TIMEOUT] Notice playback duration exceeded. Restoring Idle Screen."));
      clearActiveNotice();
    }

    // 3. Audio Equalizer Animation (During Playing State Only; throttled inside)
    renderEqualizerGraphic();

    // 3b. Synchronized Auto-Paging Carousel for Live Broadcast (Every 3.5s while active)
    tickBroadcastCarousel(now);

    // 4. Smooth Rotation of Daily Notices (Paginated & Multi-Notice Rotation)
    // When idle and notices exist, smoothly displays notice pages every 4s, and rotates notices!
    if (!isNoticeActive && currentState == STATE_IDLE_DAILY_NOTICES) {
      if (!isScreenRendered) {
        if (dailyNoticesCount > 0) {
          renderDailyNoticesScreen();
        } else {
          renderStandbyScreen();
        }
      } else if (dailyNoticesCount > 0) {
        if (now - lastDailyRotateTime >= 4000) {
          lastDailyRotateTime = now;
          int totalPages = dailyTotalPages(dailyNotices[currentDailyNoticeIndex]);

          if (currentDailyNoticePage + 1 < totalPages) {
            // Next page of current notice
            currentDailyNoticePage++;
            renderDailyNoticeCard();
          } else {
            // Current notice is done, reset page and advance to next notice if multiple exist
            currentDailyNoticePage = 0;
            if (dailyNoticesCount > 1) {
              currentDailyNoticeIndex = (currentDailyNoticeIndex + 1) % dailyNoticesCount;
              printAsciiDailyNotice(dailyNotices[currentDailyNoticeIndex], currentDailyNoticeIndex + 1, dailyNoticesCount);
              renderDailyNoticeCard();
            } else if (totalPages > 1) {
              // Only 1 notice, but has multiple pages: loop back to page 0
              renderDailyNoticeCard();
            }
          }
        }
      }
    }
  }

  void refreshScreen() {
    if (currentState == STATE_PLAYING_ANNOUNCEMENT && isNoticeActive) {
      renderPlayingScreen();
    } else if (currentState == STATE_IDLE_DAILY_NOTICES) {
      if (dailyNoticesCount > 0) {
        renderDailyNoticesScreen();
      } else {
        renderStandbyScreen();
      }
    }
  }

  // --------------------------------------------------------------------------
  // Equalizer Graphic: 16 bars in the bottom 8 pixel rows, so each frame sends
  // one page (~130 bytes) over I2C. Also called from the audio stream's progress
  // callback, so it throttles itself.
  // --------------------------------------------------------------------------
  void renderEqualizerGraphic() {
    if (!isNoticeActive) return;
    unsigned long now = millis();
    if (now - lastAnimTime < OLED_EQ_FRAME_MS) return;
    lastAnimTime = now;
    animFrame = (animFrame + 1) % 16;

    static const uint8_t waveHeights[16] = {2, 4, 7, 8, 6, 3, 7, 8, 5, 6, 3, 7, 5, 2, 8, 4};
    canvas.fillRect(0, OLED_HEIGHT - OLED_EQ_HEIGHT, OLED_WIDTH, OLED_EQ_HEIGHT, 0);
    for (int i = 0; i < 16; i++) {
      int h = waveHeights[(i + animFrame) % 16];
      canvas.fillRect(1 + (i * 8), OLED_HEIGHT - h, 5, h, 1);
    }
    flush();
  }

  void resetEqualizerGraphic() {
    canvas.fillRect(0, OLED_HEIGHT - OLED_EQ_HEIGHT, OLED_WIDTH, OLED_EQ_HEIGHT, 0);
    flush();
  }

private:
  // --------------------------------------------------------------------------
  // OLED panel driver (SH1106 page addressing; also valid on an SSD1306)
  // --------------------------------------------------------------------------
  bool probeOled(uint8_t address) {
    Wire.beginTransmission(address);
    if (Wire.endTransmission() != 0) return false;
    oledAddress = address;
    return true;
  }

  bool sendCommands(const uint8_t* commands, size_t count) {
    Wire.beginTransmission(oledAddress);
    Wire.write((uint8_t)0x00);  // Control byte: command stream
    Wire.write(commands, count);
    return Wire.endTransmission() == 0;
  }

  void initPanel() {
    static const uint8_t initSequence[] = {
      0xAE,              // Display off
      0xD5, 0x80,        // Clock divide
      0xA8, 0x3F,        // Multiplex: 64 rows
      0xD3, 0x00,        // Display offset 0
      0x40,              // Start line 0
      0x8D, 0x14,        // Charge pump on (SSD1306)
      0xAD, 0x8B,        // DC-DC on (SH1106)
      (uint8_t)(OLED_ROTATION == 2 ? 0xA0 : 0xA1),  // Segment remap
      (uint8_t)(OLED_ROTATION == 2 ? 0xC0 : 0xC8),  // COM scan direction
      0xDA, 0x12,        // COM pins
      0x81, 0xCF,        // Contrast
      0xD9, 0xF1,        // Pre-charge
      0xDB, 0x40,        // VCOMH
      0xA4,              // Show RAM content
      0xA6,              // Normal (not inverted)
      0xAF               // Display on
    };
    sendCommands(initSequence, sizeof(initSequence));
  }

  // Sends the canvas to the panel: only pages that differ from what it already shows.
  void flush(bool everything = false) {
    if (!isDisplayReady) return;
    const uint8_t* buffer = canvas.getBuffer();
    const int rowBytes = (OLED_WIDTH + 7) / 8;
    bool ok = true;

    for (int page = 0; page < OLED_PAGES && ok; page++) {
      // The canvas stores rows; the panel wants one byte per column (bit 0 = top row of the page)
      uint8_t pageBytes[OLED_WIDTH];
      bool changed = everything;
      for (int x = 0; x < OLED_WIDTH; x++) {
        uint8_t mask = 0x80 >> (x & 7);
        uint8_t column = 0;
        for (int row = 0; row < 8; row++) {
          if (buffer[(page * 8 + row) * rowBytes + (x >> 3)] & mask) column |= (1 << row);
        }
        pageBytes[x] = column;
        if (column != sentPages[page][x]) changed = true;
      }
      if (!changed) continue;

      const uint8_t address[] = {
        (uint8_t)(0xB0 | page),
        (uint8_t)(OLED_COLUMN_OFFSET & 0x0F),
        (uint8_t)(0x10 | (OLED_COLUMN_OFFSET >> 4))
      };
      ok = sendCommands(address, sizeof(address));
      for (int x = 0; x < OLED_WIDTH && ok; x += 64) {
        Wire.beginTransmission(oledAddress);
        Wire.write((uint8_t)0x40);  // Control byte: pixel data
        Wire.write(pageBytes + x, 64);
        ok = Wire.endTransmission() == 0;
      }
      if (ok) memcpy(sentPages[page], pageBytes, OLED_WIDTH);
    }

    // A panel that stops answering must never slow the speaker down
    flushFailures = ok ? 0 : flushFailures + 1;
    if (flushFailures >= 3) {
      isDisplayReady = false;
      Serial.println(F("⚠️ [OLED DISPLAY] OLED stopped answering on I2C; display turned off"));
    }
  }

  // Inverted title bar: black text on a lit strip, optional right-aligned tag
  void drawHeader(const char* title, const char* tag = nullptr) {
    canvas.fillRect(0, 0, OLED_WIDTH, OLED_HEADER_HEIGHT, 1);
    canvas.setTextSize(1);
    canvas.setTextWrap(false);
    canvas.setTextColor(0);
    canvas.setCursor(2, 1);
    canvas.print(title);
    if (tag) {
      canvas.setCursor(OLED_WIDTH - 2 - (int)strlen(tag) * 6, 1);
      canvas.print(tag);
    }
    canvas.setTextColor(1);
  }

  void printCentered(const char* text, int y) {
    canvas.setTextSize(1);
    canvas.setTextColor(1);
    canvas.setCursor((OLED_WIDTH - (int)strlen(text) * 6) / 2, y);
    canvas.print(text);
  }

  // Live broadcast paging: 3 lines of 21 characters under the title
  static const int PLAYING_LINES_PER_PAGE = 3;

  const String& playingMessage() const {
    return activeNotice.summary.length() > 0 ? activeNotice.summary : activeNotice.title;
  }

  int playingTotalPages() const {
    int totalLines = countWrappedLines(playingMessage(), OLED_TEXT_COLS);
    int totalPages = (totalLines + PLAYING_LINES_PER_PAGE - 1) / PLAYING_LINES_PER_PAGE;
    return totalPages < 1 ? 1 : totalPages;
  }

  // Daily notice paging: a two-line title leaves 2 summary lines per page, a one-line title 3
  int dailyTitleLines(const DisplayNotice& notice) const {
    return countWrappedLines(notice.title, OLED_TEXT_COLS) > 1 ? 2 : 1;
  }

  int dailyTotalPages(const DisplayNotice& notice) const {
    int linesPerPage = 4 - dailyTitleLines(notice);
    const String& summaryText = notice.summary.length() > 0 ? notice.summary : notice.title;
    int totalPages = (countWrappedLines(summaryText, OLED_TEXT_COLS) + linesPerPage - 1) / linesPerPage;
    return totalPages < 1 ? 1 : totalPages;
  }

  // --------------------------------------------------------------------------
  // Playing Notice Screen (Broadcast Mode)
  // --------------------------------------------------------------------------
  void renderPlayingScreen() {
    currentBroadcastPage = 0;
    lastAnimTime = 0;
    renderPlayingContentCard();
    isScreenRendered = true;
    renderEqualizerGraphic();
  }

  // --------------------------------------------------------------------------
  // Broadcast Notice Content Card (Auto-paged every 3.5s during live speech)
  // Header (state + page), one title line, 3 lines of the spoken text.
  // The bottom 8 rows belong to the equalizer and are left alone.
  // --------------------------------------------------------------------------
  void renderPlayingContentCard() {
    bool isEmergency = activeNotice.priority.equalsIgnoreCase("EMERGENCY");
    int totalPages = playingTotalPages();
    if (currentBroadcastPage >= totalPages) currentBroadcastPage = 0;

    canvas.fillRect(0, 0, OLED_WIDTH, OLED_HEIGHT - OLED_EQ_HEIGHT, 0);
    char pageTag[8] = "";
    if (totalPages > 1) {
      snprintf(pageTag, sizeof(pageTag), "%d/%d", currentBroadcastPage + 1, totalPages);
    }
    drawHeader(isEmergency ? "! EMERGENCY !" : "NOW PLAYING", totalPages > 1 ? pageTag : nullptr);

    drawWrappedText(activeNotice.title, 0, 12, OLED_TEXT_COLS, 1, 0, true);
    canvas.drawFastHLine(0, 21, OLED_WIDTH, 1);
    drawWrappedText(playingMessage(), 0, 24, OLED_TEXT_COLS, PLAYING_LINES_PER_PAGE,
                    currentBroadcastPage * PLAYING_LINES_PER_PAGE);
    flush();
  }

  // --------------------------------------------------------------------------
  // Daily Notice Screen (always starts at Notice 1, Page 1)
  // --------------------------------------------------------------------------
  void renderDailyNoticesScreen() {
    if (dailyNoticesCount == 0) {
      renderStandbyScreen();
      return;
    }

    currentDailyNoticeIndex = 0;
    currentDailyNoticePage = 0;
    lastDailyRotateTime = millis();
    renderDailyNoticeCard();
  }

  // --------------------------------------------------------------------------
  // Daily Notice Card: header (notice n/total, page), a priority/department
  // line, the title (1-2 lines) and 3 or 2 lines of summary per page.
  // --------------------------------------------------------------------------
  void renderDailyNoticeCard() {
    if (dailyNoticesCount == 0) return;
    const DisplayNotice& notice = dailyNotices[currentDailyNoticeIndex];

    int titleLines = dailyTitleLines(notice);
    int linesPerPage = 4 - titleLines;
    int totalPages = dailyTotalPages(notice);
    if (currentDailyNoticePage >= totalPages) currentDailyNoticePage = 0;

    canvas.fillScreen(0);
    char headerBuf[16];
    char pageTag[8] = "";
    snprintf(headerBuf, sizeof(headerBuf), "NOTICE %d/%d", currentDailyNoticeIndex + 1, dailyNoticesCount);
    if (totalPages > 1) {
      snprintf(pageTag, sizeof(pageTag), "P%d/%d", currentDailyNoticePage + 1, totalPages);
    }
    drawHeader(headerBuf, totalPages > 1 ? pageTag : "ON");

    // Priority tag (lit box for anything above normal), then the department
    int metaX = 0;
    if (notice.priority.length() > 0 && !notice.priority.equalsIgnoreCase("NORMAL")) {
      String tag = notice.priority.substring(0, 9);
      tag.toUpperCase();
      int tagWidth = tag.length() * 6 + 3;
      canvas.fillRect(0, 11, tagWidth, 9, 1);
      canvas.setTextColor(0);
      canvas.setCursor(2, 12);
      canvas.print(tag);
      canvas.setTextColor(1);
      metaX = tagWidth + 3;
    }
    String meta = notice.department.length() > 0 ? notice.department : notice.category;
    int metaChars = (OLED_WIDTH - metaX) / 6;
    if ((int)meta.length() > metaChars) meta = meta.substring(0, metaChars - 2) + "..";
    canvas.setCursor(metaX, 12);
    canvas.print(meta);

    drawWrappedText(notice.title, 0, 22, OLED_TEXT_COLS, titleLines, 0, true);
    int dividerY = 22 + titleLines * OLED_LINE_PITCH;
    canvas.drawFastHLine(0, dividerY, OLED_WIDTH, 1);

    const String& summaryText = notice.summary.length() > 0 ? notice.summary : notice.title;
    drawWrappedText(summaryText, 0, dividerY + 3, OLED_TEXT_COLS, linesPerPage, currentDailyNoticePage * linesPerPage);

    flush();
    isScreenRendered = true;
  }

  void printAsciiPlayingBanner(const DisplayNotice& n) {
    Serial.println(F("\n╔══════════════════════════════════════════════════════════════════════╗"));
    if (n.priority.equalsIgnoreCase("EMERGENCY")) {
      Serial.println(F("║ 🚨 EMERGENCY CAMPUS BROADCAST ACTIVE                                ║"));
    } else {
      Serial.println(F("║ 📢 NOW BROADCASTING NOTICE THROUGH 8Ω SPEAKER & 1.3\" OLED           ║"));
    }
    Serial.println(F("╠══════════════════════════════════════════════════════════════════════╣"));
    Serial.print(F("║ Title:      ")); Serial.println(n.title);
    Serial.print(F("║ Priority:   ")); Serial.print(n.priority);
    Serial.print(F("  | Department: ")); Serial.println(n.department);
    if (n.summary.length() > 0) {
      Serial.print(F("║ Message:    ")); Serial.println(n.summary);
    }
    Serial.println(F("║ Audio Out:  MAX98357A I2S (BCLK:26, LRC:25, DIN:27) -> 8Ω Speaker  ║"));
    Serial.println(F("║ Display:    1.3\" OLED 128x64 I2C (SDA:23, SCL:18)                  ║"));
    Serial.println(F("║ LED:        GPIO 21 ACTIVE (Notice Broadcasting Indicator)          ║"));
    Serial.println(F("╚══════════════════════════════════════════════════════════════════════╝\n"));
  }

  void printAsciiDailyNotice(const DisplayNotice& n, int index, int total) {
    Serial.print(F("📰 [DAILY NOTICE ")); Serial.print(index); Serial.print(F("/")); Serial.print(total);
    Serial.print(F("] ")); Serial.print(n.title);
    Serial.print(F(" (")); Serial.print(n.department); Serial.print(F(" - ")); Serial.print(n.priority); Serial.println(F(")"));
  }
};

#endif // ECHOSPHERE_DISPLAY_MANAGER_H
