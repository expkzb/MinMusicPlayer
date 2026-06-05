#include <Arduino.h>
#include <M5Cardputer.h>
#include <SD.h>
#include <SPI.h>
#include <Audio.h>
#include <Preferences.h>

#include <algorithm>
#include <vector>

namespace {

constexpr int SD_CS = 12;
constexpr int SD_MOSI = 14;
constexpr int SD_SCLK = 40;
constexpr int SD_MISO = 39;

constexpr int I2S_BCLK = 41;
constexpr int I2S_LRCK = 43;
constexpr int I2S_DOUT = 42;

constexpr uint8_t ES8311_ADDR = 0x18;
constexpr uint8_t MAX_SCAN_DEPTH = 6;
constexpr uint32_t UI_MIN_REFRESH_MS = 80;
constexpr int TITLE_VISIBLE_COLUMNS = 26;
constexpr int ARTIST_VISIBLE_COLUMNS = 26;
constexpr int PATH_VISIBLE_COLUMNS = 30;
constexpr int FOLDER_VISIBLE_COLUMNS = 28;
constexpr int STATUS_VISIBLE_COLUMNS = 30;
constexpr int COVER_MAX_BYTES = 512 * 1024;
constexpr const char* COVER_TEMP_PATH = "/.minmusic_cover.img";
constexpr uint8_t DEFAULT_AUDIO_VOLUME = 10;
constexpr const char* SETTINGS_NAMESPACE = "minmusic";
constexpr const char* VOLUME_SETTING_KEY = "volume";
constexpr uint32_t AUDIO_FADE_IN_MS = 180;
constexpr uint32_t AUDIO_PREROLL_MS = 90;
constexpr bool COVER_ART_ENABLED = false;
constexpr uint32_t PROGRESS_REFRESH_MS = 1000;
constexpr uint16_t LCD_BG = 0xA6D2;
constexpr uint16_t LCD_PANEL = 0xB733;
constexpr uint16_t LCD_PANEL_DARK = 0x8E4F;
constexpr uint16_t LCD_TEXT = 0x1986;
constexpr uint16_t LCD_DIM = 0x4349;
constexpr uint16_t LCD_AMBER = 0x2A46;
constexpr uint16_t LCD_FRAME = 0x4B8A;
constexpr uint32_t SERIAL_DEBUG_INTERVAL_MS = 0;
constexpr bool SERIAL_AUDIO_INFO = false;
constexpr int AUDIO_BUFFER_BYTES = 80 * 1024;
constexpr uint8_t ES8311_DAC_VOLUME_ACTIVE = 0xBF;
constexpr uint8_t ES8311_DAC_RAMP_RATE = 0x08;
constexpr bool USE_M5_SPEAKER_OUTPUT = true;
constexpr uint8_t M5_SPEAKER_CHANNEL = 0;
constexpr uint8_t M5_SPEAKER_MAX_VOLUME = 128;
constexpr size_t SPEAKER_PCM_BUFFER_SAMPLES = 4096;
constexpr uint8_t SPEAKER_PCM_BUFFER_COUNT = 3;
constexpr uint32_t AUDIO_FADE_OUT_MS = 80;
constexpr uint32_t AUDIO_STOP_SETTLE_MS = 60;

SPIClass sdSpi(FSPI);
Audio audio(false, 3, I2S_NUM_0);
Preferences preferences;

enum class CoverType : uint8_t {
  None,
  Jpeg,
  Png,
};

std::vector<String> tracks;
std::vector<String> folders;
std::vector<size_t> shuffleOrder;

String currentFolder = "/Musics";
String statusLine = "Booting";
String trackTitle;
String trackArtist;
String trackAlbum;
bool sdReady = false;
bool playing = false;
bool paused = false;
bool shuffleEnabled = false;
bool folderPicker = false;
bool helpVisible = false;
bool codecReady = false;
bool redrawNow = true;
bool fullRedrawNow = true;
bool autoAdvancePending = false;
bool serialReceivingFile = false;
bool coverAvailable = false;
bool coverNeedsDraw = false;
bool fadeInActive = false;
bool fadeInPending = false;
bool preferencesReady = false;
CoverType coverType = CoverType::None;
int16_t speakerPcmBuffers[SPEAKER_PCM_BUFFER_COUNT][SPEAKER_PCM_BUFFER_SAMPLES];

uint8_t volumeLevel = DEFAULT_AUDIO_VOLUME;
uint8_t fadeVolumeApplied = DEFAULT_AUDIO_VOLUME;
uint8_t speakerPcmBufferIndex = 0;
size_t currentIndex = 0;
size_t shufflePos = 0;
size_t folderCursor = 0;
size_t serialReceiveSize = 0;
size_t serialReceived = 0;
uint32_t lastUiRefresh = 0;
uint32_t lastDebugPrint = 0;
uint32_t serialLastReceiveMs = 0;
uint32_t fadeInStartMs = 0;
uint32_t fadeInPendingStartMs = 0;
uint32_t lastProgressRefresh = 0;

String serialLine;
String serialReceivePath;
File serialReceiveFile;
String coverPath = COVER_TEMP_PATH;

String lowerCopy(String value) {
  value.toLowerCase();
  return value;
}

bool hasAudioExtension(const String& path) {
  String lower = lowerCopy(path);
  return lower.endsWith(".mp3") || lower.endsWith(".wav") || lower.endsWith(".m4a");
}

bool isM4a(const String& path) {
  return lowerCopy(path).endsWith(".m4a");
}

String basenameOf(const String& path) {
  int slash = path.lastIndexOf('/');
  return slash >= 0 ? path.substring(slash + 1) : path;
}

String normalizedChildPath(const String& parent, const File& entry) {
  String path = entry.path();
  if (path.startsWith("/")) {
    return path;
  }
  return parent == "/" ? "/" + path : parent + "/" + path;
}

uint8_t utf8CharBytes(uint8_t first) {
  if ((first & 0x80) == 0) {
    return 1;
  }
  if ((first & 0xE0) == 0xC0) {
    return 2;
  }
  if ((first & 0xF0) == 0xE0) {
    return 3;
  }
  if ((first & 0xF8) == 0xF0) {
    return 4;
  }
  return 1;
}

String utf8TrimColumns(const String& value, int maxColumns) {
  String out;
  int columns = 0;
  for (int i = 0; i < value.length();) {
    uint8_t first = static_cast<uint8_t>(value[i]);
    uint8_t bytes = utf8CharBytes(first);
    int charColumns = bytes == 1 ? 1 : 2;
    if (columns + charColumns > maxColumns) {
      break;
    }
    for (uint8_t j = 0; j < bytes && i + j < value.length(); ++j) {
      out += value[i + j];
    }
    i += bytes;
    columns += charColumns;
  }
  return out;
}

String playbackStatusFor(const String& path) {
  return isM4a(path) ? "Playing M4A" : "Playing";
}

void requestRedraw(bool full = false);

uint8_t audioVolumeForUserVolume(uint8_t userVolume) {
  return std::min<uint8_t>(userVolume, 21);
}

void applyAudioVolume(uint8_t userVolume) {
  uint8_t audioStep = audioVolumeForUserVolume(userVolume);
  audio.setVolume(audioStep);
  if (USE_M5_SPEAKER_OUTPUT) {
    M5Cardputer.Speaker.setVolume((static_cast<uint16_t>(audioStep) * M5_SPEAKER_MAX_VOLUME) / 21);
  }
}

void loadSettings() {
  preferencesReady = preferences.begin(SETTINGS_NAMESPACE, false);
  if (!preferencesReady) {
    return;
  }
  volumeLevel = preferences.getUChar(VOLUME_SETTING_KEY, DEFAULT_AUDIO_VOLUME);
  if (volumeLevel > 21) {
    volumeLevel = DEFAULT_AUDIO_VOLUME;
  }
}

void saveVolumeSetting() {
  if (preferencesReady) {
    preferences.putUChar(VOLUME_SETTING_KEY, volumeLevel);
  }
}

String formatTime(uint32_t seconds) {
  uint32_t minutes = seconds / 60;
  uint32_t secs = seconds % 60;
  char buffer[12];
  snprintf(buffer, sizeof(buffer), "%02lu:%02lu", static_cast<unsigned long>(minutes), static_cast<unsigned long>(secs));
  return String(buffer);
}

String playbackProgressText() {
  if (!playing) {
    return "00:00/00:00";
  }
  uint32_t current = audio.getAudioCurrentTime();
  uint32_t duration = audio.getAudioFileDuration();
  if (duration > 0 && current > duration) {
    current = duration;
  }
  return formatTime(current) + "/" + formatTime(duration);
}

String valueAfterPrefix(const String& line, const char* prefix) {
  if (!line.startsWith(prefix)) {
    return "";
  }
  String value = line.substring(strlen(prefix));
  value.trim();
  return value;
}

void updateMetadataFromLine(const char* info) {
  String line = info;
  String value = valueAfterPrefix(line, "Title: ");
  if (value.length() > 0) {
    trackTitle = value;
  }
  value = valueAfterPrefix(line, "Artist: ");
  if (value.length() > 0) {
    trackArtist = value;
  }
  value = valueAfterPrefix(line, "Album: ");
  if (value.length() > 0) {
    trackAlbum = value;
  }
  value = valueAfterPrefix(line, "Album Artist: ");
  if (trackArtist.length() == 0 && value.length() > 0) {
    trackArtist = value;
  }
  requestRedraw();
}

String displayTitle() {
  if (trackTitle.length() > 0) {
    return trackTitle;
  }
  return tracks.empty() ? "No songs" : basenameOf(tracks[currentIndex]);
}

String displayArtist() {
  if (trackArtist.length() > 0) {
    return trackArtist;
  }
  return trackAlbum;
}

void resetTrackMetadata() {
  trackTitle = "";
  trackArtist = "";
  trackAlbum = "";
  coverAvailable = false;
  coverNeedsDraw = false;
  coverType = CoverType::None;
  if (sdReady) {
    SD.remove(coverPath);
  }
}

bool isJpegMagic(const uint8_t* data) {
  return data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF;
}

bool isPngMagic(const uint8_t* data) {
  return data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E && data[3] == 0x47 &&
         data[4] == 0x0D && data[5] == 0x0A && data[6] == 0x1A && data[7] == 0x0A;
}

bool findImageMagic(File& file, size_t start, size_t length, size_t& imagePos, CoverType& type) {
  if (!file || start >= file.size()) {
    return false;
  }

  size_t end = std::min(start + length, static_cast<size_t>(file.size()));
  if (!file.seek(start)) {
    return false;
  }

  uint8_t prev[7] = {};
  size_t prevCount = 0;
  size_t pos = start;
  uint8_t buffer[256];
  while (pos < end) {
    size_t toRead = std::min(sizeof(buffer), end - pos);
    size_t count = file.read(buffer, toRead);
    if (count == 0) {
      break;
    }
    for (size_t i = 0; i < count; ++i) {
      uint8_t window[8] = {};
      size_t windowCount = 0;
      for (size_t j = 0; j < prevCount; ++j) {
        window[windowCount++] = prev[j];
      }
      window[windowCount++] = buffer[i];
      if (windowCount >= 3 && isJpegMagic(window + windowCount - 3)) {
        imagePos = pos + i - 2;
        type = CoverType::Jpeg;
        return true;
      }
      if (windowCount >= 8 && isPngMagic(window + windowCount - 8)) {
        imagePos = pos + i - 7;
        type = CoverType::Png;
        return true;
      }
      if (prevCount < sizeof(prev)) {
        prev[prevCount++] = buffer[i];
      } else {
        memmove(prev, prev + 1, sizeof(prev) - 1);
        prev[sizeof(prev) - 1] = buffer[i];
      }
    }
    pos += count;
  }
  return false;
}

bool copyBytes(File& file, File& out, size_t count) {
  uint8_t buffer[512];
  while (count > 0) {
    size_t readLen = std::min(sizeof(buffer), count);
    size_t actual = file.read(buffer, readLen);
    if (actual == 0) {
      return false;
    }
    if (out.write(buffer, actual) != actual) {
      return false;
    }
    count -= actual;
  }
  return true;
}

bool copyJpegCover(File& file, size_t imagePos, size_t maxBytes) {
  if (!sdReady || !file || imagePos >= file.size() || maxBytes < 4) {
    return false;
  }

  SD.remove(coverPath);
  File out = SD.open(coverPath, FILE_WRITE);
  if (!out) {
    return false;
  }

  if (!file.seek(imagePos)) {
    out.close();
    SD.remove(coverPath);
    return false;
  }

  uint8_t buffer[512];
  uint8_t previous = 0;
  size_t remaining = std::min(maxBytes, static_cast<size_t>(file.size()) - imagePos);
  while (remaining > 0) {
    size_t count = file.read(buffer, std::min(sizeof(buffer), remaining));
    if (count == 0) {
      break;
    }
    for (size_t i = 0; i < count; ++i) {
      if (previous == 0xFF && buffer[i] == 0xD9) {
        out.write(buffer, i + 1);
        out.close();
        return true;
      }
      previous = buffer[i];
    }
    if (out.write(buffer, count) != count) {
      out.close();
      SD.remove(coverPath);
      return false;
    }
    remaining -= count;
  }
  out.close();
  SD.remove(coverPath);
  return false;
}

uint32_t readBigEndian32(const uint8_t* data) {
  return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
         (static_cast<uint32_t>(data[2]) << 8) | static_cast<uint32_t>(data[3]);
}

bool copyPngCover(File& file, size_t imagePos, size_t maxBytes) {
  if (!sdReady || !file || imagePos >= file.size() || maxBytes < 20) {
    return false;
  }

  SD.remove(coverPath);
  File out = SD.open(coverPath, FILE_WRITE);
  if (!out) {
    return false;
  }

  if (!file.seek(imagePos)) {
    out.close();
    SD.remove(coverPath);
    return false;
  }

  uint8_t header[8];
  if (file.read(header, sizeof(header)) != sizeof(header) || !isPngMagic(header) ||
      out.write(header, sizeof(header)) != sizeof(header)) {
    out.close();
    SD.remove(coverPath);
    return false;
  }

  size_t copied = sizeof(header);
  while (copied + 12 <= maxBytes) {
    uint8_t chunkHeader[8];
    if (file.read(chunkHeader, sizeof(chunkHeader)) != sizeof(chunkHeader)) {
      break;
    }

    uint32_t dataLen = readBigEndian32(chunkHeader);
    size_t chunkBytes = static_cast<size_t>(dataLen) + 12;
    if (chunkBytes > maxBytes - copied || out.write(chunkHeader, sizeof(chunkHeader)) != sizeof(chunkHeader)) {
      break;
    }

    if (!copyBytes(file, out, static_cast<size_t>(dataLen) + 4)) {
      break;
    }
    copied += chunkBytes;

    if (chunkHeader[4] == 'I' && chunkHeader[5] == 'E' && chunkHeader[6] == 'N' && chunkHeader[7] == 'D') {
      out.close();
      return true;
    }
  }

  out.close();
  SD.remove(coverPath);
  return false;
}

bool copyEmbeddedCover(File& file, size_t imagePos, CoverType type, size_t maxBytes) {
  maxBytes = std::min(maxBytes, static_cast<size_t>(COVER_MAX_BYTES));
  if (type == CoverType::Jpeg) {
    return copyJpegCover(file, imagePos, maxBytes);
  }
  if (type == CoverType::Png) {
    return copyPngCover(file, imagePos, maxBytes);
  }
  return false;
}

void extractCoverImage(File& file, const size_t pos, const size_t size) {
  size_t imagePos = 0;
  CoverType foundType = CoverType::None;
  size_t maxBytes = COVER_MAX_BYTES;
  bool found = findImageMagic(file, pos, std::min(size + static_cast<size_t>(32), static_cast<size_t>(2048)), imagePos, foundType);
  if (found && imagePos >= pos && imagePos < pos + size) {
    maxBytes = pos + size - imagePos;
  }
  if (!found) {
    found = findImageMagic(file, pos + 10, std::min(size + static_cast<size_t>(32), static_cast<size_t>(2048)), imagePos, foundType);
    if (found && imagePos >= pos + 10 && imagePos < pos + 10 + size) {
      maxBytes = pos + 10 + size - imagePos;
    }
  }
  if (!found) {
    found = findImageMagic(file, 0, std::min(static_cast<size_t>(file.size()), static_cast<size_t>(256 * 1024)), imagePos, foundType);
  }
  if (!found) {
    return;
  }
  coverType = foundType;
  coverAvailable = copyEmbeddedCover(file, imagePos, coverType, maxBytes);
  if (coverAvailable) {
    coverNeedsDraw = true;
    requestRedraw(true);
  } else {
    coverType = CoverType::None;
  }
}

void drawCenteredStatus(const String& message) {
  auto& display = M5Cardputer.Display;
  display.fillScreen(TFT_BLACK);
  display.setTextColor(TFT_WHITE, TFT_BLACK);
  display.setTextDatum(middle_center);
  display.setTextSize(1);
  display.drawString(message, display.width() / 2, display.height() / 2);
}

void collectFoldersRecursive(const String& folder, uint8_t depth) {
  if (depth > MAX_SCAN_DEPTH) {
    return;
  }

  File dir = SD.open(folder);
  if (!dir || !dir.isDirectory()) {
    if (dir) {
      dir.close();
    }
    return;
  }

  File entry = dir.openNextFile();
  while (entry) {
    if (entry.isDirectory()) {
      String path = normalizedChildPath(folder, entry);
      folders.push_back(path);
      collectFoldersRecursive(path, depth + 1);
    }
    entry.close();
    entry = dir.openNextFile();
  }
  dir.close();
}

void collectFolders() {
  folders.clear();
  collectFoldersRecursive("/", 0);

  std::sort(folders.begin(), folders.end(), [](const String& a, const String& b) {
    return lowerCopy(a) < lowerCopy(b);
  });

  if (folders.empty()) {
    folders.push_back("/Musics");
  }

  auto found = std::find(folders.begin(), folders.end(), currentFolder);
  folderCursor = found == folders.end() ? 0 : static_cast<size_t>(found - folders.begin());
}

bool collectTracksRecursive(const String& folder, uint8_t depth) {
  if (depth > MAX_SCAN_DEPTH) {
    return false;
  }
  File dir = SD.open(folder);
  if (!dir || !dir.isDirectory()) {
    if (dir) {
      dir.close();
    }
    return false;
  }

  File entry = dir.openNextFile();
  while (entry) {
    String path = normalizedChildPath(folder, entry);
    if (entry.isDirectory()) {
      collectTracksRecursive(path, depth + 1);
    } else {
      if (hasAudioExtension(path)) {
        tracks.push_back(path);
      }
    }
    entry.close();
    entry = dir.openNextFile();
  }
  dir.close();
  return true;
}

void collectTracks(const String& folder) {
  tracks.clear();
  shuffleOrder.clear();
  currentIndex = 0;
  shufflePos = 0;

  Serial.print("Scan folder: ");
  Serial.println(folder);
  if (!collectTracksRecursive(folder, 0)) {
    statusLine = "Folder not found: " + folder;
    Serial.println(statusLine);
    return;
  }

  std::sort(tracks.begin(), tracks.end(), [](const String& a, const String& b) {
    return lowerCopy(a) < lowerCopy(b);
  });

  if (tracks.empty()) {
    statusLine = "No MP3/WAV/M4A in " + folder;
  } else {
    statusLine = "Ready";
  }
  Serial.print("Track count: ");
  Serial.println(tracks.size());
  for (size_t i = 0; i < tracks.size(); ++i) {
    Serial.print("  ");
    Serial.print(i + 1);
    Serial.print(": ");
    Serial.println(tracks[i]);
  }
}

void rebuildShuffleOrder() {
  shuffleOrder.clear();
  shuffleOrder.reserve(tracks.size());
  for (size_t i = 0; i < tracks.size(); ++i) {
    shuffleOrder.push_back(i);
  }

  for (size_t i = shuffleOrder.size(); i > 1; --i) {
    size_t j = esp_random() % i;
    std::swap(shuffleOrder[i - 1], shuffleOrder[j]);
  }

  auto current = std::find(shuffleOrder.begin(), shuffleOrder.end(), currentIndex);
  if (current != shuffleOrder.end()) {
    std::iter_swap(shuffleOrder.begin(), current);
  }
  shufflePos = 0;
}

bool writeCodecRegister(uint8_t reg, uint8_t value);
bool startTrack(size_t index);
void requestRedraw(bool full);

size_t nextIndexFrom(size_t index, int direction) {
  if (tracks.empty()) {
    return 0;
  }
  if (direction > 0) {
    return (index + 1) % tracks.size();
  }
  return index == 0 ? tracks.size() - 1 : index - 1;
}

void fadeOutCurrentAudio() {
  if (!playing) {
    return;
  }

  uint8_t targetVolume = audioVolumeForUserVolume(volumeLevel);
  uint8_t startVolume = fadeInActive || fadeInPending ? fadeVolumeApplied : targetVolume;
  uint8_t lastVolume = startVolume;
  uint32_t started = millis();
  while (millis() - started < AUDIO_FADE_OUT_MS) {
    if (!paused) {
      audio.loop();
    }
    uint32_t elapsed = millis() - started;
    uint8_t nextVolume = static_cast<uint8_t>((static_cast<uint32_t>(startVolume) * (AUDIO_FADE_OUT_MS - elapsed)) /
                                              AUDIO_FADE_OUT_MS);
    if (nextVolume != lastVolume) {
      lastVolume = nextVolume;
      applyAudioVolume(nextVolume);
    }
    delay(2);
  }
  applyAudioVolume(0);
  delay(AUDIO_STOP_SETTLE_MS);
}

void stopPlayback(bool fadeOut = false, bool restoreVolume = true) {
  if (fadeOut) {
    fadeOutCurrentAudio();
  }
  if (playing && !paused) {
    audio.pauseResume();
    delay(AUDIO_STOP_SETTLE_MS);
  }
  audio.stopSong();
  fadeInActive = false;
  fadeInPending = false;
  if (restoreVolume) {
    applyAudioVolume(volumeLevel);
  } else {
    applyAudioVolume(0);
  }
  playing = false;
  paused = false;
}

void requestRedraw(bool full) {
  redrawNow = true;
  fullRedrawNow = fullRedrawNow || full;
}

void requestFadeIn() {
  fadeInPending = true;
  fadeInActive = false;
  fadeInPendingStartMs = millis();
  fadeVolumeApplied = 0;
  applyAudioVolume(0);
}

void beginFadeIn() {
  fadeInPending = false;
  fadeInActive = true;
  fadeInStartMs = millis();
  fadeVolumeApplied = 0;
  applyAudioVolume(0);
}

void updateFadeIn() {
  if (fadeInPending) {
    if (millis() - fadeInPendingStartMs < AUDIO_PREROLL_MS) {
      return;
    }
    beginFadeIn();
  }

  if (!fadeInActive) {
    return;
  }

  uint32_t elapsed = millis() - fadeInStartMs;
  uint8_t targetVolume = audioVolumeForUserVolume(volumeLevel);
  uint8_t nextVolume = targetVolume;
  if (elapsed < AUDIO_FADE_IN_MS) {
    nextVolume = static_cast<uint8_t>((static_cast<uint32_t>(targetVolume) * elapsed) / AUDIO_FADE_IN_MS);
  } else {
    fadeInActive = false;
  }

  if (nextVolume != fadeVolumeApplied) {
    fadeVolumeApplied = nextVolume;
    applyAudioVolume(nextVolume);
  }
  if (!fadeInActive) {
    applyAudioVolume(volumeLevel);
  }
}

void drawProgressLine() {
  auto& display = M5Cardputer.Display;
  display.setTextDatum(top_left);
  display.setTextSize(1);
  display.setTextColor(LCD_TEXT, LCD_PANEL_DARK);
  display.fillRect(12, 104, 104, 18, LCD_PANEL_DARK);
  display.drawString(playbackProgressText(), 14, 105);
}

void updateProgressRefresh() {
  if (folderPicker || helpVisible || !playing || redrawNow || millis() - lastProgressRefresh < PROGRESS_REFRESH_MS) {
    return;
  }
  lastProgressRefresh = millis();
  drawProgressLine();
}

void moveTrack(int direction) {
  if (tracks.empty()) {
    return;
  }

  if (shuffleEnabled && direction > 0) {
    if (shuffleOrder.empty() || shufflePos + 1 >= shuffleOrder.size()) {
      rebuildShuffleOrder();
    } else {
      ++shufflePos;
    }
    startTrack(shuffleOrder[shufflePos]);
    return;
  }

  if (shuffleEnabled && direction < 0 && !shuffleOrder.empty() && shufflePos > 0) {
    --shufflePos;
    startTrack(shuffleOrder[shufflePos]);
    return;
  }

  startTrack(nextIndexFrom(currentIndex, direction));
}

bool startTrack(size_t index) {
  if (tracks.empty() || index >= tracks.size()) {
    statusLine = "No tracks";
    requestRedraw();
    return false;
  }

  const String& path = tracks[index];
  currentIndex = index;
  resetTrackMetadata();
  lastProgressRefresh = 0;

  if (USE_M5_SPEAKER_OUTPUT) {
    M5Cardputer.Speaker.stop(M5_SPEAKER_CHANNEL);
  }
  stopPlayback(false, false);
  applyAudioVolume(0);
  Serial.print("Open track: ");
  Serial.println(path);
  bool connected = audio.connecttoFS(SD, path.c_str());
  Serial.print("Open result: ");
  Serial.println(connected ? "OK" : "FAILED");
  playing = connected;
  paused = false;
  if (!connected) {
    statusLine = "Open failed";
  } else if (!codecReady) {
    statusLine = "ES8311 init failed";
  } else {
    statusLine = playbackStatusFor(path);
  }
  if (connected && codecReady) {
    requestFadeIn();
  } else {
    applyAudioVolume(volumeLevel);
  }
  requestRedraw();

  if (shuffleEnabled) {
    auto pos = std::find(shuffleOrder.begin(), shuffleOrder.end(), currentIndex);
    if (pos != shuffleOrder.end()) {
      shufflePos = static_cast<size_t>(pos - shuffleOrder.begin());
    }
  }
  return connected;
}

void reloadCurrentFolder() {
  stopPlayback();
  collectFolders();
  collectTracks(currentFolder);
  if (shuffleEnabled) {
    rebuildShuffleOrder();
  }
  if (!tracks.empty()) {
    startTrack(0);
  }
  requestRedraw(true);
}

bool drawCoverArt() {
  auto& display = M5Cardputer.Display;
  display.fillRect(4, 24, 60, 60, TFT_BLACK);

  bool drawn = false;
  File cover = SD.open(coverPath);
  if (cover) {
    if (coverType == CoverType::Jpeg) {
      drawn = display.drawJpg(&cover, 4, 24, 60, 60, 0, 0, 1.0f);
    } else if (coverType == CoverType::Png) {
      drawn = display.drawPng(&cover, 4, 24, 60, 60, 0, 0, 1.0f);
    }
    cover.close();
  }

  if (!drawn) {
    coverAvailable = false;
    coverNeedsDraw = false;
    coverType = CoverType::None;
    SD.remove(coverPath);
    return false;
  }
  coverNeedsDraw = false;
  return true;
}

void drawMusicGlyph(int x, int y, uint16_t color, uint16_t bg) {
  auto& display = M5Cardputer.Display;
  display.fillRect(x, y, 14, 18, bg);
  display.fillCircle(x + 4, y + 13, 3, color);
  display.drawLine(x + 7, y + 13, x + 7, y + 2, color);
  display.drawLine(x + 7, y + 2, x + 12, y + 4, color);
  display.drawLine(x + 7, y + 3, x + 12, y + 5, color);
}

void drawMainUi() {
  auto& display = M5Cardputer.Display;
  if (fullRedrawNow) {
    display.fillScreen(LCD_BG);
  }
  display.setTextDatum(top_left);
  display.setTextSize(1);

  display.drawRect(2, 2, display.width() - 4, display.height() - 4, LCD_FRAME);
  display.drawRect(4, 4, display.width() - 8, display.height() - 8, LCD_PANEL_DARK);

  display.fillRect(6, 6, display.width() - 12, 18, LCD_PANEL_DARK);
  display.setTextColor(LCD_AMBER, LCD_PANEL_DARK);
  display.drawString("MINMUSIC", 10, 8);

  String count = tracks.empty() ? "0/0" : String(currentIndex + 1) + "/" + String(tracks.size());
  display.setTextColor(LCD_DIM, LCD_PANEL_DARK);
  display.drawString(count, 190, 8);

  if (coverAvailable && (fullRedrawNow || coverNeedsDraw)) {
    drawCoverArt();
  }

  int textX = coverAvailable ? 72 : 4;
  int textCols = coverAvailable ? 16 : 20;
  String title = utf8TrimColumns(displayTitle(), textCols);
  String artist = utf8TrimColumns(displayArtist(), coverAvailable ? 16 : 20);

  display.fillRect(8, 28, display.width() - 16, 48, LCD_PANEL);
  display.drawRect(8, 28, display.width() - 16, 48, LCD_FRAME);
  display.setTextColor(LCD_TEXT, LCD_PANEL);
  drawMusicGlyph(textX + 10, 33, LCD_TEXT, LCD_PANEL);
  display.drawString(title, textX + 28, 34);
  display.setTextColor(LCD_DIM, LCD_PANEL);
  display.drawString(artist.length() > 0 ? artist : "--", textX + 28, 56);

  String state = paused ? "PAUSE" : (playing ? "PLAY" : "STOP");
  String shuffle = shuffleEnabled ? "SHUFFLE" : "ORDER";
  String volume = "VOL " + String(volumeLevel);

  display.fillRect(8, 82, display.width() - 16, 44, LCD_PANEL_DARK);
  display.drawRect(8, 82, display.width() - 16, 44, LCD_FRAME);
  display.setTextColor(LCD_AMBER, LCD_PANEL_DARK);
  display.drawString(state, 14, 87);
  display.setTextColor(LCD_DIM, LCD_PANEL_DARK);
  display.drawString(shuffle, 74, 87);
  display.drawString(volume, 170, 87);
  drawProgressLine();
  display.setTextColor(LCD_AMBER, LCD_PANEL_DARK);
  display.drawString(utf8TrimColumns(statusLine, 12), 128, 105);
}

void drawHelpOverlay() {
  auto& display = M5Cardputer.Display;
  display.fillScreen(TFT_BLACK);
  display.setTextDatum(top_left);
  display.setTextSize(1);
  display.setTextColor(TFT_WHITE, TFT_BLACK);
  display.drawString("Keys", 4, 4);
  display.drawString("Enter/Space  play pause", 4, 24);
  display.drawString("; / .        prev next", 4, 42);
  display.drawString("[ / ]        volume", 4, 60);
  display.drawString("S            shuffle", 4, 78);
  display.drawString("F            folders", 4, 96);
  display.drawString("I or BKSP    close", 4, 114);
}

void drawFolderPicker() {
  auto& display = M5Cardputer.Display;
  display.fillScreen(TFT_BLACK);
  display.setTextDatum(top_left);
  display.setTextSize(1);
  display.setTextColor(TFT_WHITE, TFT_BLACK);
  display.drawString("Folders", 4, 4);

  const size_t visibleRows = 5;
  size_t start = folderCursor >= visibleRows ? folderCursor - visibleRows + 1 : 0;
  for (size_t row = 0; row < visibleRows && start + row < folders.size(); ++row) {
    size_t index = start + row;
    int y = 24 + static_cast<int>(row) * 18;
    uint16_t color = index == folderCursor ? TFT_BLACK : TFT_WHITE;
    uint16_t bg = index == folderCursor ? TFT_WHITE : TFT_BLACK;
    display.setTextColor(color, bg);
    display.fillRect(0, y - 2, display.width(), 16, bg);
    display.drawString(utf8TrimColumns(folders[index], FOLDER_VISIBLE_COLUMNS), 4, y);
  }

  display.setTextColor(TFT_DARKGREY, TFT_BLACK);
  display.drawString(",/< ./> select, ENT open, BKSP exit", 4, 120);
}

bool titleScrollDue() {
  return false;
}

void refreshUi() {
  if (!redrawNow && !titleScrollDue()) {
    return;
  }
  if (millis() - lastUiRefresh < UI_MIN_REFRESH_MS) {
    return;
  }
  lastUiRefresh = millis();

  if (folderPicker) {
    drawFolderPicker();
  } else if (helpVisible) {
    drawHelpOverlay();
  } else {
    drawMainUi();
  }
  redrawNow = false;
  fullRedrawNow = false;
}

bool keyWasTyped(const Keyboard_Class::KeysState& keys, char target) {
  for (auto c : keys.word) {
    if (c == target) {
      return true;
    }
  }
  return false;
}

bool backWasPressed(const Keyboard_Class::KeysState& keys) {
  return keys.del || keyWasTyped(keys, '\x1b');
}

void adjustVolume(int delta) {
  int next = static_cast<int>(volumeLevel) + delta;
  if (next < 0) {
    next = 0;
  } else if (next > 21) {
    next = 21;
  }
  if (next == volumeLevel) {
    return;
  }
  volumeLevel = static_cast<uint8_t>(next);
  if (!fadeInActive && !fadeInPending) {
    applyAudioVolume(volumeLevel);
  }
  saveVolumeSetting();
  requestRedraw();
}

void handleFolderKeys(const Keyboard_Class::KeysState& keys) {
  if (keyWasTyped(keys, '.') || keyWasTyped(keys, '>')) {
    if (!folders.empty()) {
      folderCursor = (folderCursor + 1) % folders.size();
    }
    requestRedraw();
  }

  if (keyWasTyped(keys, ';') || keyWasTyped(keys, ':') || keyWasTyped(keys, ',') || keyWasTyped(keys, '<')) {
    if (!folders.empty()) {
      folderCursor = folderCursor == 0 ? folders.size() - 1 : folderCursor - 1;
    }
    requestRedraw();
  }

  if (keys.enter && !folders.empty()) {
    currentFolder = folders[folderCursor];
    folderPicker = false;
    reloadCurrentFolder();
  }

  if (backWasPressed(keys)) {
    folderPicker = false;
    requestRedraw(true);
  }
}

void handleMainKeys(const Keyboard_Class::KeysState& keys) {
  if (helpVisible) {
    if (keyWasTyped(keys, 'i') || keyWasTyped(keys, 'I') || backWasPressed(keys)) {
      helpVisible = false;
      requestRedraw(true);
    }
    return;
  }

  if (keyWasTyped(keys, 'i') || keyWasTyped(keys, 'I')) {
    helpVisible = true;
    requestRedraw(true);
    return;
  }

  if (keys.enter || keyWasTyped(keys, ' ')) {
    if (playing) {
      bool pausing = !paused;
      if (pausing) {
        fadeOutCurrentAudio();
      }
      if (audio.pauseResume()) {
        paused = !paused;
        if (paused) {
          fadeInActive = false;
          fadeInPending = false;
        } else {
          requestFadeIn();
        }
        statusLine = paused ? "Paused" : playbackStatusFor(tracks[currentIndex]);
      }
    } else if (!tracks.empty()) {
      startTrack(currentIndex);
    }
    requestRedraw();
  }

  if (keyWasTyped(keys, '.') || keyWasTyped(keys, '>')) {
    moveTrack(1);
  }

  if (keyWasTyped(keys, ';') || keyWasTyped(keys, ':') || keyWasTyped(keys, ',') || keyWasTyped(keys, '<')) {
    moveTrack(-1);
  }

  if (keyWasTyped(keys, '[') || keyWasTyped(keys, '{')) {
    adjustVolume(-1);
  }

  if (keyWasTyped(keys, ']') || keyWasTyped(keys, '}')) {
    adjustVolume(1);
  }

  if (keyWasTyped(keys, 's') || keyWasTyped(keys, 'S')) {
    shuffleEnabled = !shuffleEnabled;
    if (shuffleEnabled) {
      rebuildShuffleOrder();
    }
    statusLine = shuffleEnabled ? "Shuffle on" : "Shuffle off";
    requestRedraw();
  }

  if (keyWasTyped(keys, 'f') || keyWasTyped(keys, 'F')) {
    collectFolders();
    folderPicker = true;
    requestRedraw(true);
  }
}

void handleKeyboard() {
  if (!M5Cardputer.Keyboard.isChange() || !M5Cardputer.Keyboard.isPressed()) {
    return;
  }

  Keyboard_Class::KeysState keys = M5Cardputer.Keyboard.keysState();
  if (folderPicker) {
    handleFolderKeys(keys);
  } else {
    handleMainKeys(keys);
  }
}

bool beginSd() {
  sdSpi.begin(SD_SCLK, SD_MISO, SD_MOSI, SD_CS);
  bool ok = SD.begin(SD_CS, sdSpi, 40000000);
  Serial.print("SD mount: ");
  Serial.println(ok ? "OK" : "FAILED");
  return ok;
}

bool writeCodecRegister(uint8_t reg, uint8_t value) {
  return M5Cardputer.In_I2C.writeRegister8(ES8311_ADDR, reg, value, 100000);
}

bool initCodec() {
  bool ok = writeCodecRegister(0x00, 0x80);
  delay(10);
  ok = writeCodecRegister(0x01, 0xB5) && ok;
  ok = writeCodecRegister(0x02, 0x18) && ok;
  ok = writeCodecRegister(0x0D, 0x01) && ok;
  ok = writeCodecRegister(0x12, 0x00) && ok;
  ok = writeCodecRegister(0x13, 0x10) && ok;
  ok = writeCodecRegister(0x32, ES8311_DAC_VOLUME_ACTIVE) && ok;
  ok = writeCodecRegister(0x37, ES8311_DAC_RAMP_RATE) && ok;
  return ok;
}

void setupAudio() {
  codecReady = initCodec();
  Serial.print("ES8311 init: ");
  Serial.println(codecReady ? "OK" : "FAILED");
  if (!codecReady) {
    statusLine = "ES8311 init failed";
  }
  audio.setBufsize(AUDIO_BUFFER_BYTES, 0);
  if (USE_M5_SPEAKER_OUTPUT) {
    M5Cardputer.Speaker.begin();
  } else {
    audio.setPinout(I2S_BCLK, I2S_LRCK, I2S_DOUT);
  }
  applyAudioVolume(volumeLevel);
}

void printDebugSnapshot() {
  Serial.print("DBG sd=");
  Serial.print(sdReady ? "OK" : "FAIL");
  Serial.print(" codec=");
  Serial.print(codecReady ? "OK" : "FAIL");
  Serial.print(" tracks=");
  Serial.print(tracks.size());
  Serial.print(" index=");
  Serial.print(tracks.empty() ? 0 : currentIndex + 1);
  Serial.print(" playing=");
  Serial.print(playing ? "Y" : "N");
  Serial.print(" paused=");
  Serial.print(paused ? "Y" : "N");
  Serial.print(" status=");
  Serial.print(statusLine);
  if (!tracks.empty()) {
    Serial.print(" file=");
    Serial.print(tracks[currentIndex]);
  }
  Serial.println();
}

void printTrackList() {
  Serial.print("LIST ");
  Serial.print(tracks.size());
  Serial.println(" tracks");
  for (size_t i = 0; i < tracks.size(); ++i) {
    Serial.print(i + 1);
    Serial.print("/");
    Serial.print(tracks.size());
    Serial.print(" ");
    Serial.println(tracks[i]);
  }
}

void startUploadedFile() {
  collectTracks(currentFolder);
  for (size_t i = 0; i < tracks.size(); ++i) {
    if (tracks[i] == serialReceivePath) {
      startTrack(i);
      return;
    }
  }
  statusLine = "Uploaded, not in playlist";
  requestRedraw();
}

void processSerialCommand(String line) {
  line.trim();
  if (line.length() == 0) {
    return;
  }

  if (line == "DBG") {
    printDebugSnapshot();
    return;
  }

  if (line == "LIST") {
    printTrackList();
    return;
  }

  if (line == "NEXT") {
    moveTrack(1);
    return;
  }

  if (line.startsWith("PUT ")) {
    int sizeSep = line.lastIndexOf(' ');
    if (!sdReady || sizeSep <= 4) {
      Serial.println("PUT ERROR bad command");
      return;
    }

    serialReceivePath = line.substring(4, sizeSep);
    serialReceiveSize = static_cast<size_t>(line.substring(sizeSep + 1).toInt());
    serialReceived = 0;
    if (!serialReceivePath.startsWith("/") || serialReceiveSize == 0) {
      Serial.println("PUT ERROR bad args");
      return;
    }

    stopPlayback();
    SD.remove(serialReceivePath);
    serialReceiveFile = SD.open(serialReceivePath, FILE_WRITE);
    if (!serialReceiveFile) {
      Serial.println("PUT ERROR open failed");
      return;
    }
    serialReceivingFile = true;
    serialLastReceiveMs = millis();
    statusLine = "Receiving file";
    requestRedraw();
    Serial.println("PUT READY");
    return;
  }

  Serial.println("CMD ERROR unknown");
}

void receiveSerialFileBytes() {
  static uint8_t buffer[512];
  if (!serialReceiveFile) {
    serialReceivingFile = false;
    Serial.println("PUT ERROR file closed");
    return;
  }

  while (Serial.available() && serialReceived < serialReceiveSize) {
    size_t remaining = serialReceiveSize - serialReceived;
    size_t wanted = std::min(sizeof(buffer), remaining);
    size_t count = Serial.readBytes(buffer, wanted);
    if (count == 0) {
      break;
    }
    serialReceiveFile.write(buffer, count);
    serialReceived += count;
    serialLastReceiveMs = millis();
  }

  if (serialReceived >= serialReceiveSize) {
    serialReceiveFile.close();
    serialReceivingFile = false;
    Serial.print("PUT OK ");
    Serial.print(serialReceivePath);
    Serial.print(" ");
    Serial.println(serialReceived);
    startUploadedFile();
  } else if (millis() - serialLastReceiveMs > 10000) {
    serialReceiveFile.close();
    serialReceivingFile = false;
    statusLine = "Receive timeout";
    requestRedraw();
    Serial.print("PUT ERROR timeout ");
    Serial.print(serialReceived);
    Serial.print("/");
    Serial.println(serialReceiveSize);
  }
}

void handleSerialDebug() {
  if (serialReceivingFile) {
    receiveSerialFileBytes();
    return;
  }

  while (Serial.available()) {
    char c = static_cast<char>(Serial.read());
    if (c == '\n') {
      processSerialCommand(serialLine);
      serialLine = "";
    } else if (c != '\r' && serialLine.length() < 180) {
      serialLine += c;
    }
  }
}

}  // namespace

void audio_eof_mp3(const char*) {
  autoAdvancePending = true;
}

void audio_info(const char* info) {
  if (SERIAL_AUDIO_INFO) {
    Serial.println(info);
  }
}

void audio_process_extern(int16_t* buff, uint16_t len, bool* continueI2S) {
  if (!USE_M5_SPEAKER_OUTPUT || buff == nullptr || len == 0) {
    *continueI2S = true;
    return;
  }

  *continueI2S = false;
  if (audio.getBitsPerSample() != 16) {
    return;
  }

  uint8_t channels = audio.getChannels();
  if (channels == 0) {
    channels = 2;
  }
  bool stereo = channels > 1;
  size_t sampleCount = static_cast<size_t>(len) * (stereo ? 2 : 1);
  if (sampleCount > SPEAKER_PCM_BUFFER_SAMPLES) {
    sampleCount = SPEAKER_PCM_BUFFER_SAMPLES;
  }

  int16_t* target = speakerPcmBuffers[speakerPcmBufferIndex];
  memcpy(target, buff, sampleCount * sizeof(int16_t));
  speakerPcmBufferIndex = (speakerPcmBufferIndex + 1) % SPEAKER_PCM_BUFFER_COUNT;

  while (M5Cardputer.Speaker.isPlaying(M5_SPEAKER_CHANNEL) >= 2) {
    delay(1);
  }

  uint32_t sampleRate = audio.getSampleRate();
  if (sampleRate == 0) {
    sampleRate = 44100;
  }
  M5Cardputer.Speaker.playRaw(target, sampleCount, sampleRate, stereo, 1, M5_SPEAKER_CHANNEL, false);
}

void audio_id3data(const char* info) {
  updateMetadataFromLine(info);
}

void audio_id3image(File& file, const size_t pos, const size_t size) {
  if (!COVER_ART_ENABLED) {
    return;
  }
  extractCoverImage(file, pos, size);
}

void setup() {
  Serial.begin(115200);
  Serial.setDebugOutput(false);
  setCpuFrequencyMhz(240);
  delay(1500);
  Serial.println();
  Serial.println("MinMusicPlayer boot");
  loadSettings();

  auto cfg = M5.config();
  cfg.internal_spk = USE_M5_SPEAKER_OUTPUT;
  cfg.internal_mic = false;
  M5Cardputer.begin(cfg, true);
  M5Cardputer.Display.setRotation(1);
  M5Cardputer.Display.setFont(&fonts::efontCN_16);
  drawCenteredStatus("MinMusicPlayer");

  sdReady = beginSd();
  setupAudio();

  if (!sdReady) {
    statusLine = "microSD mount failed";
    requestRedraw(true);
    return;
  }

  reloadCurrentFolder();
  printDebugSnapshot();
}

void loop() {
  M5Cardputer.update();
  handleSerialDebug();
  handleKeyboard();

  if (playing && !paused) {
    audio.loop();
    updateFadeIn();
  }
  updateProgressRefresh();

  if (autoAdvancePending) {
    autoAdvancePending = false;
    moveTrack(1);
  } else if (playing && !paused && !audio.isRunning()) {
    moveTrack(1);
  }

  refreshUi();
  if (SERIAL_DEBUG_INTERVAL_MS > 0 && millis() - lastDebugPrint > SERIAL_DEBUG_INTERVAL_MS) {
    lastDebugPrint = millis();
    printDebugSnapshot();
  }
  delay(1);
}
