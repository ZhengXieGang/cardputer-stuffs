#pragma once

#include <stdint.h>

#include "audio_engine.h"
#include "input_controller.h"

#ifdef ARDUINO
#include <M5GFX.h>
#include <M5Unified.h>
#endif

namespace piano {

class PianoView {
 public:
  void begin();
  void onInputEvent(const InputEvent& event, uint32_t nowMs);
  void update(uint32_t nowMs, const AudioVisualState& audioState);

 private:
  struct Banner {
    bool active = false;
    SourceId source = SourceId::Da;
    NoteId note = NoteId::C;
    float x = 0.0f;
    float targetX = 0.0f;
    float velocity = 0.0f;
    float impact = 0.0f;
    uint32_t bornMs = 0;
    bool imageTriggered = false;
    uint32_t imageStartedAtMs = 0;
    uint32_t releasedAtMs = 0;
    uint16_t jitterSeed = 0;
  };

  static constexpr uint8_t kBannerCount = 8;
  static uint16_t noteColor(NoteId note);
  static const uint16_t* glyph(SourceId source);
  void addBanner(NoteId note, SourceId source, uint32_t nowMs);
  void draw(const AudioVisualState& audioState, uint32_t nowMs);
  void drawStatus(const AudioVisualState& audioState);
  void drawBanners(const AudioVisualState& audioState, uint32_t nowMs);
  void drawKeyboard(const AudioVisualState& audioState);
  bool noteActive(const AudioVisualState& audioState, NoteId note) const;
  bool noteHeld(const AudioVisualState& audioState, NoteId note) const;
  bool isNewestBannerForNote(const Banner& banner) const;

  Banner _banners[kBannerCount]{};
  uint32_t _lastFrameMs = 0;
  bool _dirty = true;
  bool _initialized = false;
#ifdef ARDUINO
  M5Canvas _canvas{&M5.Display};
#endif
};

}  // namespace piano
