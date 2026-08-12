#pragma once

#include <stdint.h>

#include "audio_engine.h"

namespace piano {

enum class InputEventType : uint8_t {
  NoteOn,
  NoteOff,
  SourceChanged,
  ModeChanged,
  VolumeChanged,
  PedalChanged,
};

struct InputEvent {
  InputEventType type = InputEventType::NoteOn;
  NoteId note = NoteId::C;
  SourceId source = SourceId::Da;
  PianoMode mode = PianoMode::Keyboard;
  uint8_t volume = 0;
  bool pedal = false;
};

class InputController {
 public:
  explicit InputController(AudioEngine& audio) : _audio(audio) {}

  void begin();
  void poll(uint32_t nowMs);
  bool popEvent(InputEvent& event);
  SourceId source() const { return _source; }
  PianoMode mode() const { return _mode; }
  uint8_t volume() const { return _volume; }
  bool pedal() const { return _pedal; }

 private:
  static bool mapSource(char key, SourceId& source);
  static bool mapNote(char key, NoteId& note);
  static char normalizeKey(char key);
  void pushEvent(const InputEvent& event);
  void toggleMode(uint32_t nowMs);
  void pollKeyboard(uint32_t nowMs);
  void pollImu(uint32_t nowMs);
  void triggerImuNote(NoteId note);
  void setVolume(int delta);

  AudioEngine& _audio;
  SourceId _source = SourceId::Da;
  PianoMode _mode = PianoMode::Keyboard;
  uint8_t _volume = 180;
  bool _pedal = false;
  bool _tabHeld = false;
  bool _ctrlHeld = false;
  bool _fnVolumeUpHeld = false;
  bool _fnVolumeDownHeld = false;
  bool _pressedNotes[static_cast<uint8_t>(NoteId::Count)]{};
  bool _pressedKeys[128]{};
  int8_t _imuNote = -1;
  bool _imuRearmPending = false;
  ImuQuantizerState _imuQuantizer{};
  ImuStillnessState _imuStillness{};
  InputEvent _events[24]{};
  uint8_t _eventHead = 0;
  uint8_t _eventTail = 0;
};

}  // namespace piano
