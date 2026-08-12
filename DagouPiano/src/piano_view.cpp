#include "piano_view.h"

#include <math.h>
#include <stdio.h>

#include "chicken_sprite.h"
#include "dog_sprite.h"

#ifdef ARDUINO
#include <M5Unified.h>
#endif

namespace piano {
namespace {
constexpr uint16_t kBackground = 0x0841;
constexpr uint16_t kStatusBackground = 0x18E3;
constexpr uint16_t kWhiteKey = 0xFFFF;
constexpr uint16_t kBlackKey = 0x10A2;
constexpr uint16_t kKeyOutline = 0x4208;

// 六个 16×16 简体汉字点阵。它们由 Noto Sans CJK SC Medium 离线阈值化生成，
// 固件运行时只读取这些常量，不加载中文字体，也不会因为 UTF-8 字符串编码而乱码。
constexpr uint16_t kGlyphDa[16] = {
    0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x7FFE, 0x7FFE, 0x03C0,
    0x03C0, 0x0240, 0x0660, 0x0C30, 0x0C38, 0x381C, 0x700E, 0x0000};
constexpr uint16_t kGlyphGou[16] = {
    0x4080, 0x6D80, 0x3980, 0x31FE, 0x7B06, 0x5E06, 0x0BF6, 0x19B6,
    0x1936, 0x3936, 0x69B6, 0x49F6, 0x0906, 0x0804, 0x180C, 0x703C};
constexpr uint16_t kGlyphJiao[16] = {
    0x0004, 0x0004, 0x7EC4, 0x66C4, 0x66C4, 0x66C4, 0x66C4, 0x66C4,
    0x66C4, 0x66C4, 0x7EFC, 0x60E4, 0x6004, 0x0004, 0x0004, 0x0004};
constexpr uint16_t kGlyphDing[16] = {
    0x0000, 0x7DFE, 0x6410, 0x6410, 0x6410, 0x6410, 0x6410, 0x6410,
    0x6410, 0x7C10, 0x6010, 0x6010, 0x0010, 0x00F0, 0x0060, 0x0000};
constexpr uint16_t kGlyphDong[16] = {
    0x0040, 0x00C0, 0x79FC, 0x498C, 0x4FD8, 0x4E70, 0x4870, 0x48F8,
    0x4F8E, 0x4E42, 0x6870, 0x7810, 0x4180, 0x40F0, 0x003C, 0x0008};
constexpr uint16_t kGlyphJi[16] = {
    0x0020, 0x0060, 0x7FFC, 0x0584, 0x05A4, 0x65B4, 0x2D8C, 0x3998,
    0x1980, 0x19FE, 0x1C02, 0x3C06, 0x65FE, 0x6006, 0x4006, 0x001C};

constexpr NoteId kWhiteNotes[7] = {
    NoteId::C, NoteId::D, NoteId::E, NoteId::F,
    NoteId::G, NoteId::A, NoteId::B};
constexpr char kWhiteLabels[7] = {'A', 'S', 'D', 'F', 'G', 'H', 'J'};
constexpr NoteId kBlackNotes[5] = {
    NoteId::Cs, NoteId::Ds, NoteId::Fs, NoteId::Gs, NoteId::As};
constexpr char kBlackLabels[5] = {'E', 'R', 'Y', 'U', 'I'};

uint8_t asciiGlyphRow(char character, uint8_t row) {
  static constexpr uint8_t digits[][7] = {
      {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},
      {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
      {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},
      {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},
      {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},
      {0x1F, 0x10, 0x10, 0x1E, 0x01, 0x01, 0x1E},
      {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},
      {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
      {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},
      {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
  };
  static constexpr uint8_t letters[][7] = {
      {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // A
      {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}, // B
      {0x0F, 0x10, 0x10, 0x10, 0x10, 0x10, 0x0F}, // C
      {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}, // D
      {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, // E
      {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, // F
      {0x0F, 0x10, 0x10, 0x17, 0x11, 0x11, 0x0F}, // G
      {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // H
      {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, // I
      {0x01, 0x01, 0x01, 0x01, 0x11, 0x11, 0x0E}, // J
      {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, // K
      {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}, // L
      {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, // M
      {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}, // N
      {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // O
      {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, // P
      {0x0E, 0x11, 0x11, 0x11, 0x13, 0x15, 0x0E}, // Q
      {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}, // R
      {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, // S
      {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, // T
      {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // U
      {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}, // V
      {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}, // W
      {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}, // X
      {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}, // Y
      {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}, // Z
  };
  if (row >= 7) return 0;
  if (character >= '0' && character <= '9') return digits[character - '0'][row];
  if (character >= 'A' && character <= 'Z') return letters[character - 'A'][row];
  if (character == '-') return row == 3 ? 0x1F : 0;
  return 0;
}

#ifdef ARDUINO
void drawAsciiStatus(M5Canvas& canvas, const char* text, int x, int y,
                     uint16_t color) {
  constexpr int scale = 2;
  constexpr int advance = 12;
  for (const char* cursor = text; *cursor != '\0'; ++cursor, x += advance) {
    char character = *cursor;
    if (character >= 'a' && character <= 'z') character = static_cast<char>(character - 'a' + 'A');
    for (uint8_t row = 0; row < 7; ++row) {
      const uint8_t bits = asciiGlyphRow(character, row);
      for (uint8_t column = 0; column < 5; ++column) {
        if (bits & (0x10u >> column)) canvas.fillRect(x + column * scale, y + row * scale,
                                                       scale, scale, color);
      }
    }
  }
}

uint16_t fadeColor(uint16_t color, uint8_t alpha) {
  const uint8_t r = static_cast<uint8_t>(((color >> 11) & 0x1F) * alpha / 255);
  const uint8_t g = static_cast<uint8_t>(((color >> 5) & 0x3F) * alpha / 255);
  const uint8_t b = static_cast<uint8_t>((color & 0x1F) * alpha / 255);
  return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

void drawBitmap(M5Canvas& canvas, const uint16_t* bits, int x, int y,
                uint16_t color) {
  for (uint8_t row = 0; row < 16; ++row) {
    for (uint8_t col = 0; col < 16; ++col) {
      if (bits[row] & (0x8000u >> col)) {
        canvas.drawPixel(x + col, y + row, color);
      }
    }
  }
}

uint16_t blendColor(uint16_t background, uint16_t foreground, uint8_t alpha) {
  const uint16_t inv = static_cast<uint16_t>(255 - alpha);
  const uint8_t br = static_cast<uint8_t>((background >> 11) & 0x1F);
  const uint8_t bg = static_cast<uint8_t>((background >> 5) & 0x3F);
  const uint8_t bb = static_cast<uint8_t>(background & 0x1F);
  const uint8_t fr = static_cast<uint8_t>((foreground >> 11) & 0x1F);
  const uint8_t fg = static_cast<uint8_t>((foreground >> 5) & 0x3F);
  const uint8_t fb = static_cast<uint8_t>(foreground & 0x1F);
  const uint8_t r = static_cast<uint8_t>((br * inv + fr * alpha + 127) / 255);
  const uint8_t g = static_cast<uint8_t>((bg * inv + fg * alpha + 127) / 255);
  const uint8_t b = static_cast<uint8_t>((bb * inv + fb * alpha + 127) / 255);
  return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

uint16_t readSpritePixel(const uint16_t* pixels, uint32_t index) {
#ifdef ARDUINO
  return pgm_read_word(&pixels[index]);
#else
  return pixels[index];
#endif
}

uint8_t readSpriteAlpha(const uint8_t* alphas, uint32_t index) {
#ifdef ARDUINO
  return pgm_read_byte(&alphas[index]);
#else
  return alphas[index];
#endif
}

float spriteImageOpacity(uint32_t imageAgeMs) {
  // Keep the opacity climb: a small 10% alpha is visible immediately, it
  // ramps up for the first 0.8 s, then gradually becomes more transparent
  // during a very long hold.
  if (imageAgeMs < 800) {
    return 0.10f + 0.80f * static_cast<float>(imageAgeMs) / 800.0f;
  }
  const float progress = clampFloat(static_cast<float>(imageAgeMs - 800) / 5000.0f,
                                    0.0f, 1.0f);
  // 0.8 秒时透明度为 10%，长按逐渐降到 40% 不透明度（透明度 60%）。
  return 0.90f - progress * 0.50f;
}

void drawJellySprite(M5Canvas& canvas, const uint16_t* pixels,
                     const uint8_t* alphas, uint16_t width, uint16_t height,
                     float opacity, uint32_t ageMs) {
  if (opacity <= 0.0f) return;
  const float time = static_cast<float>(ageMs) * 0.001f;
  const float globalX = sinf(time * 18.0f) * 1.7f + sinf(time * 31.0f) * 0.7f;
  const float globalY = sinf(time * 14.0f + 0.6f) * 1.1f;
  const float stretchX = 1.0f + sinf(time * 11.0f) * 0.055f;
  const float stretchY = 1.0f - sinf(time * 11.0f) * 0.040f;
  const int baseX = (240 - static_cast<int>(width)) / 2;
  const int baseY = 15;
  for (uint16_t y = 0; y < height; ++y) {
    const float rowPhase = static_cast<float>(y) * 0.22f;
    const float rowShift = globalX + sinf(time * 22.0f + rowPhase) * 2.0f +
                           sinf(time * 9.0f + rowPhase * 0.35f) * 0.8f;
    const float sourceY = (static_cast<float>(y) - height * 0.5f) /
                              stretchY +
                          height * 0.5f +
                          sinf(time * 16.0f + static_cast<float>(y) * 0.11f) * 0.45f;
    const int sy = clampInt(static_cast<int>(sourceY + 0.5f), 0,
                            static_cast<int>(height) - 1);
    for (uint16_t x = 0; x < width; ++x) {
      const float sourceX = (static_cast<float>(x) - width * 0.5f) /
                                stretchX +
                            width * 0.5f +
                            sinf(time * 19.0f + static_cast<float>(x) * 0.17f +
                                 static_cast<float>(y) * 0.045f) * 0.55f;
      const int sx = clampInt(static_cast<int>(sourceX + 0.5f), 0,
                              static_cast<int>(width) - 1);
      const uint32_t sourceIndex = static_cast<uint32_t>(sy) * width +
                                   static_cast<uint32_t>(sx);
      const uint8_t sourceAlpha = readSpriteAlpha(alphas, sourceIndex);
      const uint8_t alpha = static_cast<uint8_t>(sourceAlpha * opacity);
      if (alpha == 0) continue;
      const int destX = baseX + static_cast<int>(x) + static_cast<int>(rowShift);
      const int destY = baseY + static_cast<int>(y + globalY);
      canvas.drawPixel(destX, destY,
                       blendColor(kBackground,
                                  readSpritePixel(pixels, sourceIndex), alpha));
    }
  }
}
#endif
}

void PianoView::begin() {
#ifdef ARDUINO
  _canvas.setColorDepth(16);
  _canvas.createSprite(240, 135);
  _canvas.setFont(&fonts::Font0);
  _canvas.setTextSize(1);
#endif
  _initialized = true;
  _dirty = true;
}

uint16_t PianoView::noteColor(NoteId note) {
  // Deliberately vivid but dark-enough-on-black colors for the tiny display.
  constexpr uint16_t colors[12] = {
      0xF800, 0xFBE0, 0xFFE0, 0x87F0, 0x07E0, 0x07FF,
      0x05FF, 0x041F, 0x801F, 0xF81F, 0xF810, 0xFD20};
  const uint8_t index = static_cast<uint8_t>(note);
  return index < 12 ? colors[index] : 0xFFFF;
}

const uint16_t* PianoView::glyph(SourceId source) {
  switch (source) {
    case SourceId::Da: return kGlyphDa;
    case SourceId::Gou: return kGlyphGou;
    case SourceId::Jiao: return kGlyphJiao;
    case SourceId::Ding: return kGlyphDing;
    case SourceId::Dong: return kGlyphDong;
    case SourceId::Ji: return kGlyphJi;
    default: return kGlyphDa;
  }
}

void PianoView::addBanner(NoteId note, SourceId source, uint32_t nowMs) {
  for (int i = kBannerCount - 1; i > 0; --i) {
    _banners[i] = _banners[i - 1];
    if (_banners[i].active) {
      _banners[i].targetX += 28.0f;
      // The impact is intentionally injected into the existing spring instead
      // of teleporting old glyphs.  A quick run of notes therefore produces a
      // visible shove, overshoot and settling wave across the banner row.
      _banners[i].velocity += 2.8f;
      _banners[i].impact = fminf(1.0f, _banners[i].impact + 0.72f);
    }
  }
  _banners[0] = Banner{};
  _banners[0].active = true;
  _banners[0].source = source;
  _banners[0].note = note;
  _banners[0].x = -24.0f;
  _banners[0].targetX = 4.0f;
  _banners[0].velocity = 3.8f;
  _banners[0].impact = 1.0f;
  _banners[0].bornMs = nowMs;
  if (source == SourceId::Jiao || source == SourceId::Ji) {
    // The image belongs to the sound onset itself.  It must not wait for
    // Ctrl, a long key hold, or the audio voice's later Sustain stage.
    _banners[0].imageTriggered = true;
    _banners[0].imageStartedAtMs = nowMs;
  }
  _banners[0].jitterSeed = static_cast<uint16_t>(nowMs ^
                                                 (static_cast<uint8_t>(source) * 257u) ^
                                                 (static_cast<uint8_t>(note) * 911u));
  _dirty = true;
}

void PianoView::onInputEvent(const InputEvent& event, uint32_t nowMs) {
  if (event.type == InputEventType::NoteOn) {
    addBanner(event.note, event.source, nowMs);
  } else if (event.type == InputEventType::SourceChanged) {
    // A source change must cancel the visual effect immediately.  The old
    // voice is intentionally allowed to finish in AudioEngine, but its image
    // must not leak into the newly selected source.
    for (auto& banner : _banners) {
      const bool hasSprite = banner.source == SourceId::Jiao ||
                             banner.source == SourceId::Ji;
      if (banner.active && hasSprite && banner.source != event.source) {
        banner.imageTriggered = false;
        banner.releasedAtMs = nowMs;
      }
    }
  }
  _dirty = true;
}

bool PianoView::noteActive(const AudioVisualState& audioState, NoteId note) const {
  for (const auto& voice : audioState.voices) {
    if (voice.active && voice.note == note) return true;
  }
  return false;
}

bool PianoView::noteHeld(const AudioVisualState& audioState, NoteId note) const {
  for (const auto& voice : audioState.voices) {
    if (voice.active && voice.keyDown && voice.note == note) return true;
  }
  return false;
}

bool PianoView::isNewestBannerForNote(const Banner& banner) const {
  // Only the newest banner of a pitch may follow the key/voice state.  Older
  // banners of the same note keep their fade-out and can never be resurrected
  // by a later press, source switch, or held key.
  for (const auto& other : _banners) {
    if (&other != &banner && other.active && other.note == banner.note &&
        other.bornMs > banner.bornMs) {
      return false;
    }
  }
  return true;
}

void PianoView::drawStatus(const AudioVisualState& audioState) {
#ifdef ARDUINO
  _canvas.fillRect(0, 0, 240, 14, kStatusBackground);
  char status[32];
  snprintf(status, sizeof(status), "%s %s V%u %c", sourceName(audioState.source),
           modeName(audioState.mode), static_cast<unsigned>(audioState.volume),
           audioState.pedal ? 'P' : '-');
  drawAsciiStatus(_canvas, status, 3, 0, 0xFFFF);
#else
  (void)audioState;
#endif
}

void PianoView::drawBanners(const AudioVisualState& audioState, uint32_t nowMs) {
#ifdef ARDUINO
  _canvas.fillRect(0, 14, 240, 59, kBackground);

  Banner* imageBanner = nullptr;
  for (auto& banner : _banners) {
    if (!banner.active) continue;
    const bool hasSprite = banner.source == SourceId::Jiao ||
                           banner.source == SourceId::Ji;
    const bool newest = isNewestBannerForNote(banner);
    const bool held = newest && noteHeld(audioState, banner.note);
    const bool soundActive = newest && noteActive(audioState, banner.note);
    if (hasSprite && audioState.source != banner.source) {
      // Also cover source changes issued outside InputController (for example
      // a diagnostic command) and the short interval before the input event
      // reaches the view.
      banner.imageTriggered = false;
      if (banner.releasedAtMs == 0) banner.releasedAtMs = nowMs;
    }
    if (hasSprite && banner.imageTriggered) {
      if (soundActive) {
        banner.releasedAtMs = 0;
      } else if (banner.releasedAtMs == 0) {
        // The visual follows the complete voice, including its pronunciation
        // tail; only after the sound is gone does the image fade quickly.
        banner.releasedAtMs = nowMs;
      }
    } else if (held) {
      banner.releasedAtMs = 0;
    } else if (banner.releasedAtMs == 0) {
      banner.releasedAtMs = nowMs;
    }
    // The sprite starts with the source's NoteOn event, independent of Ctrl.
    if (hasSprite && audioState.source == banner.source &&
        banner.imageTriggered &&
        (imageBanner == nullptr || banner.bornMs > imageBanner->bornMs)) {
      imageBanner = &banner;
    }
  }

  if (imageBanner != nullptr) {
    const uint32_t age = nowMs - imageBanner->bornMs;
    const uint32_t imageAge = nowMs - imageBanner->imageStartedAtMs;
    float opacity = spriteImageOpacity(imageAge);
    if (imageBanner->releasedAtMs != 0) {
      const uint32_t releaseAge = nowMs - imageBanner->releasedAtMs;
      opacity *= 1.0f - clampFloat(static_cast<float>(releaseAge) / 260.0f,
                                   0.0f, 1.0f);
      if (releaseAge >= 260) {
        // 图片快速淡出后，把这条弹幕交还给普通文字路径：字会像其他文字
        // 一样继续停留约 1.3 秒再缓慢淡出，而不是和图片一起瞬间消失。
        imageBanner->imageTriggered = false;
      }
    }
    if (imageBanner->source == SourceId::Ji) {
      drawJellySprite(_canvas, kChickenSpritePixels, kChickenSpriteAlpha,
                      kChickenSpriteWidth, kChickenSpriteHeight, opacity, age);
    } else {
      drawJellySprite(_canvas, kDogSpritePixels, kDogSpriteAlpha,
                      kDogSpriteWidth, kDogSpriteHeight, opacity, age);
    }
  }

  for (auto& banner : _banners) {
    if (!banner.active) continue;
    const uint32_t age = nowMs - banner.bornMs;
    const bool newest = isNewestBannerForNote(banner);
    const bool held = newest && noteHeld(audioState, banner.note);
    const bool sustained = noteActive(audioState, banner.note);

    const uint32_t releaseAge = banner.releasedAtMs == 0
                                    ? 0
                                    : nowMs - banner.releasedAtMs;
    const uint8_t alpha = held
                              ? 255
                              : (releaseAge > 1300
                                     ? static_cast<uint8_t>(255 -
                                                            ((releaseAge - 1300) > 700
                                                                 ? 255
                                                                 : (releaseAge - 1300) * 255 / 700))
                                     : 255);
    if (alpha == 0) {
      // Fully faded banners are truly gone.  Keeping them active allowed an
      // old glyph to reappear after a later press or source switch.
      banner.active = false;
      continue;
    }
    if (banner.x >= 244.0f && !held) continue;
    const uint16_t color = noteColor(banner.note);
    const float phase = static_cast<float>(age) * 0.001f +
                        static_cast<float>(banner.jitterSeed) * 0.013f;
    const float heldAmount = held ? 1.0f : (audioState.pedal && sustained ? 0.45f : 0.0f);
    const float jitterX = heldAmount *
                          (sinf(static_cast<float>(age) * 0.071f + phase) * 1.55f +
                           sinf(static_cast<float>(age) * 0.173f + phase * 1.7f) * 0.65f);
    const float jitterY = heldAmount *
                          (cosf(static_cast<float>(age) * 0.089f + phase * 0.8f) * 1.35f +
                           sinf(static_cast<float>(age) * 0.211f + phase * 0.4f) * 0.45f);
    const float bounce = banner.impact * sinf(static_cast<float>(age) * 0.026f) * 2.8f;
    const int x = static_cast<int>(banner.x + jitterX);
    const int y = static_cast<int>(30.0f + bounce + jitterY +
                                   (audioState.pedal && sustained ? sinf(age * 0.012f) * 1.1f : 0.0f));
    const uint16_t* bits = glyph(banner.source);
    const uint16_t faded = fadeColor(color, alpha);

    // Two short impact echoes make the spring shove visible without adding
    // sprites or allocations.  They disappear as the banner settles.
    if (banner.impact > 0.02f) {
      const int trail = clampInt(static_cast<int>(banner.velocity * 0.7f), -4, 4);
      const uint8_t echoAlpha = static_cast<uint8_t>(alpha * banner.impact * 0.28f);
      drawBitmap(_canvas, bits, x - trail, y + 1, fadeColor(color, echoAlpha));
      drawBitmap(_canvas, bits, x + trail / 2, y - 1,
                 fadeColor(color, static_cast<uint8_t>(echoAlpha * 0.55f)));
    }
    // Long-held notes shake at two incommensurate rates, so the glyph does not
    // look like a repeating one-pixel timer.  The same path also gives a softer
    // tremor to a pedal-sustained note after its key is released.
    drawBitmap(_canvas, bits, x, y, faded);
  }
#else
  (void)audioState;
  (void)nowMs;
#endif
}

void PianoView::drawKeyboard(const AudioVisualState& audioState) {
#ifdef ARDUINO
  constexpr int y = 74;
  constexpr int height = 61;
  constexpr int whiteWidth = 34;
  _canvas.fillRect(0, y, 240, height, kBackground);
  for (uint8_t i = 0; i < 7; ++i) {
    const bool active = noteActive(audioState, kWhiteNotes[i]);
    const uint16_t fill = active ? noteColor(kWhiteNotes[i]) : kWhiteKey;
    const int x = i * whiteWidth;
    _canvas.fillRect(x, y, whiteWidth - 1, height, fill);
    _canvas.drawRect(x, y, whiteWidth - 1, height, kKeyOutline);
    _canvas.setTextColor(active ? 0xFFFF : 0x0000, fill);
    _canvas.setCursor(x + 13, y + 45);
    _canvas.print(kWhiteLabels[i]);
  }
  constexpr int blackWidth = 18;
  constexpr int blackHeight = 37;
  constexpr int blackCenters[5] = {34, 68, 137, 171, 205};
  for (uint8_t i = 0; i < 5; ++i) {
    const bool active = noteActive(audioState, kBlackNotes[i]);
    const int x = blackCenters[i] - blackWidth / 2;
    const uint16_t fill = active ? noteColor(kBlackNotes[i]) : kBlackKey;
    _canvas.fillRect(x, y, blackWidth, blackHeight, fill);
    _canvas.drawRect(x, y, blackWidth, blackHeight, 0x0000);
    _canvas.setTextColor(0xFFFF, fill);
    _canvas.setCursor(x + 6, y + 23);
    _canvas.print(kBlackLabels[i]);
  }
#else
  (void)audioState;
#endif
}

void PianoView::draw(const AudioVisualState& audioState, uint32_t nowMs) {
#ifdef ARDUINO
  _canvas.fillScreen(kBackground);
  drawStatus(audioState);
  drawBanners(audioState, nowMs);
  drawKeyboard(audioState);
  _canvas.pushSprite(0, 0);
#else
  (void)audioState;
  (void)nowMs;
#endif
}

void PianoView::update(uint32_t nowMs, const AudioVisualState& audioState) {
  if (!_initialized) return;
  if (!_dirty && nowMs - _lastFrameMs < 33) return;

  // Advance the spring once per rendered frame.  The previous implementation
  // integrated it on every 1 ms loop pass, which overdamped the motion before
  // the 30 FPS frame was visible.  The normalized dt keeps the same tension
  // when the main loop is briefly busy.
  const uint32_t elapsedMs = _lastFrameMs == 0 ? 33 : nowMs - _lastFrameMs;
  const float dt = clampFloat(static_cast<float>(elapsedMs) / 33.0f, 0.45f, 2.5f);
  const float damping = powf(0.72f, dt);
  for (auto& banner : _banners) {
    if (!banner.active) continue;
    const float delta = banner.targetX - banner.x;
    banner.velocity = banner.velocity * damping + delta * (0.25f * dt);
    banner.x += banner.velocity * dt;
    banner.impact *= powf(0.80f, dt);
    if (fabsf(delta) < 0.18f && fabsf(banner.velocity) < 0.18f) {
      banner.x = banner.targetX;
      banner.velocity = 0.0f;
    }
    // Off-screen banners are recycled immediately, even if their fade timer
    // has not started, so a stale glyph can never slide back into view.
    if (banner.x > 246.0f) banner.active = false;
  }
  _lastFrameMs = nowMs;
  _dirty = false;
  draw(audioState, nowMs);
}

}  // namespace piano
