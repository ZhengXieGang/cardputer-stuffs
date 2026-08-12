#include "input_controller.h"

#ifdef ARDUINO
#include <M5Cardputer.h>
#include <M5Unified.h>
#endif

namespace piano {

void InputController::begin() {
  _audio.setSource(_source);
  _audio.setVolume(_volume);
  _audio.setMode(_mode);
}

bool InputController::mapSource(char key, SourceId& source) {
  switch (key) {
    case 'z': case 'Z': source = SourceId::Da; return true;
    case 'x': case 'X': source = SourceId::Gou; return true;
    case 'c': case 'C': source = SourceId::Jiao; return true;
    case 'v': case 'V': source = SourceId::Ding; return true;
    case 'b': case 'B': source = SourceId::Dong; return true;
    case 'n': case 'N': source = SourceId::Ji; return true;
    default: return false;
  }
}

bool InputController::mapNote(char key, NoteId& note) {
  switch (key) {
    case 'a': case 'A': note = NoteId::C; return true;
    case 'e': case 'E': note = NoteId::Cs; return true;
    case 's': case 'S': note = NoteId::D; return true;
    case 'r': case 'R': note = NoteId::Ds; return true;
    case 'd': case 'D': note = NoteId::E; return true;
    case 'f': case 'F': note = NoteId::F; return true;
    case 'y': case 'Y': note = NoteId::Fs; return true;
    case 'g': case 'G': note = NoteId::G; return true;
    case 'u': case 'U': note = NoteId::Gs; return true;
    case 'h': case 'H': note = NoteId::A; return true;
    case 'i': case 'I': note = NoteId::As; return true;
    case 'j': case 'J': note = NoteId::B; return true;
    default: return false;
  }
}

char InputController::normalizeKey(char key) {
  // KeysState.word contains value_second while Ctrl/Shift/Caps is held.  A
  // physical A key must remain one state entry when it changes from 'a' to
  // 'A', otherwise pressing the pedal while holding notes looks like a
  // release followed by a new press and can leave _pressedNotes inconsistent.
  if (key >= 'A' && key <= 'Z') {
    return static_cast<char>(key - 'A' + 'a');
  }
  return key;
}

void InputController::pushEvent(const InputEvent& event) {
  const uint8_t next = static_cast<uint8_t>((_eventHead + 1) % 24);
  if (next == _eventTail) _eventTail = static_cast<uint8_t>((_eventTail + 1) % 24);
  _events[_eventHead] = event;
  _eventHead = next;
}

bool InputController::popEvent(InputEvent& event) {
  if (_eventTail == _eventHead) return false;
  event = _events[_eventTail];
  _eventTail = static_cast<uint8_t>((_eventTail + 1) % 24);
  return true;
}

void InputController::setVolume(int delta) {
  const int next = clampInt(static_cast<int>(_volume) + delta, 0, 255);
  if (next == _volume) return;
  _volume = static_cast<uint8_t>(next);
  _audio.setVolume(_volume);
  InputEvent event;
  event.type = InputEventType::VolumeChanged;
  event.volume = _volume;
  pushEvent(event);
}

void InputController::toggleMode(uint32_t nowMs) {
  if (_mode == PianoMode::Imu && _imuNote >= 0) {
    const NoteId note = static_cast<NoteId>(_imuNote);
    _audio.noteOff(note);
    InputEvent event;
    event.type = InputEventType::NoteOff;
    event.note = note;
    event.source = _source;
    pushEvent(event);
    _imuNote = -1;
  }
  _mode = _mode == PianoMode::Keyboard ? PianoMode::Imu : PianoMode::Keyboard;
  _imuQuantizer = ImuQuantizerState{};
  _imuStillness = ImuStillnessState{};
  _imuRearmPending = false;
  _audio.setMode(_mode);
  InputEvent event;
  event.type = InputEventType::ModeChanged;
  event.mode = _mode;
  pushEvent(event);
  (void)nowMs;
}

void InputController::triggerImuNote(NoteId note) {
  if (_imuNote >= 0) {
    const NoteId oldNote = static_cast<NoteId>(_imuNote);
    _audio.noteOff(oldNote);
    InputEvent offEvent;
    offEvent.type = InputEventType::NoteOff;
    offEvent.note = oldNote;
    offEvent.source = _source;
    pushEvent(offEvent);
  }
  _audio.noteOn(note);
  _imuNote = static_cast<int8_t>(note);
  InputEvent event;
  event.type = InputEventType::NoteOn;
  event.note = note;
  event.source = _source;
  pushEvent(event);
}

void InputController::pollKeyboard(uint32_t nowMs) {
#ifdef ARDUINO
  // ADV 键盘依赖 GPIO 中断置位，按键事件可能恰好落在上一轮
  // M5Cardputer.update() 之后；这里补一次读取，避免首按事件晚一拍。
  M5Cardputer.Keyboard.updateKeyList();
  const auto status = M5Cardputer.Keyboard.keysState();
  const bool ctrl = status.ctrl;
  if (ctrl != _ctrlHeld) {
    _ctrlHeld = ctrl;
    _pedal = ctrl;
    if (_pedal) _audio.pedalDown(); else _audio.pedalUp();
    InputEvent pedalEvent;
    pedalEvent.type = InputEventType::PedalChanged;
    pedalEvent.pedal = _pedal;
    pushEvent(pedalEvent);
  }

  if (status.tab && !_tabHeld) toggleMode(nowMs);
  _tabHeld = status.tab;

  // On Cardputer Adv the cursor keys are Fn-layer keys. Firmware revisions
  // expose them as W/S or [/] in keysState(). Accept both layouts.
  auto contains = [&status](char wanted) {
    for (const auto key : status.word) {
      if (key == wanted) return true;
    }
    return false;
  };
  const bool volumeUp = status.up ||
                        (status.fn && (contains('w') || contains('W') ||
                                       contains('[') || contains('+')));
  const bool volumeDown = status.down ||
                          (status.fn && (contains('s') || contains('S') ||
                                         contains(']') || contains('-')));
  if (volumeUp && !_fnVolumeUpHeld) setVolume(+8);
  if (volumeDown && !_fnVolumeDownHeld) setVolume(-8);
  _fnVolumeUpHeld = volumeUp;
  _fnVolumeDownHeld = volumeDown;

  // The Adv keyboard controller is event based.  If several key-up events
  // arrive in one interrupt burst, recover from an empty physical matrix
  // explicitly instead of trusting the printable-character list alone.  This
  // is the final guard against a voice or highlighted key remaining latched.
  if (M5Cardputer.Keyboard.isPressed() == 0) {
    for (auto& pressed : _pressedKeys) pressed = false;
    for (uint8_t i = 0; i < static_cast<uint8_t>(NoteId::Count); ++i) {
      if (!_pressedNotes[i]) continue;
      _pressedNotes[i] = false;
      const NoteId note = static_cast<NoteId>(i);
      _audio.noteOff(note);
      InputEvent event;
      event.type = InputEventType::NoteOff;
      event.note = note;
      pushEvent(event);
    }
    return;
  }

  // M5Cardputer's keyboard library intentionally omits printable keys from
  // KeysState.word while Fn is held. Do not interpret that temporary omission
  // as a release of a sustained piano key; reconcile the real key list again
  // as soon as Fn is released.
  if (status.fn) return;

  bool currentKeys[128]{};
  for (const auto key : status.word) {
    const unsigned char code = static_cast<unsigned char>(normalizeKey(key));
    if (code < 128) currentKeys[code] = true;
  }
  for (int code = 0; code < 128; ++code) {
    if (currentKeys[code] == _pressedKeys[code]) continue;
    _pressedKeys[code] = currentKeys[code];
    SourceId source;
    if (currentKeys[code] && mapSource(static_cast<char>(code), source)) {
      if (source != _source) {
        _source = source;
        _audio.setSource(_source);
        InputEvent event;
        event.type = InputEventType::SourceChanged;
        event.source = _source;
        pushEvent(event);
      }
      continue;
    }
    NoteId note;
    if (!mapNote(static_cast<char>(code), note)) continue;
    const uint8_t noteIndex = static_cast<uint8_t>(note);
    if (currentKeys[code] && !_pressedNotes[noteIndex]) {
      _pressedNotes[noteIndex] = true;
      _audio.noteOn(note);
      InputEvent event;
      event.type = InputEventType::NoteOn;
      event.note = note;
      event.source = _source;
      pushEvent(event);
    } else if (!currentKeys[code] && _pressedNotes[noteIndex]) {
      _pressedNotes[noteIndex] = false;
      _audio.noteOff(note);
      InputEvent event;
      event.type = InputEventType::NoteOff;
      event.note = note;
      pushEvent(event);
    }
  }
#else
  (void)nowMs;
#endif
}

void InputController::pollImu(uint32_t nowMs) {
  if (_mode != PianoMode::Imu) return;
#ifdef ARDUINO
  M5.Imu.update();
  const auto imu = M5.Imu.getImuData();
  const bool moved = updateImuStillness(imu.accel.x, nowMs, _imuStillness);

  if (_imuNote >= 0 && imuStillTimedOut(nowMs, _imuStillness)) {
    const NoteId note = static_cast<NoteId>(_imuNote);
    _audio.noteOff(note);
    InputEvent offEvent;
    offEvent.type = InputEventType::NoteOff;
    offEvent.note = note;
    offEvent.source = _source;
    pushEvent(offEvent);
    _imuNote = -1;
    _imuRearmPending = true;
  }

  if (updateImuQuantizer(imu.accel.x, nowMs, _imuQuantizer)) {
    triggerImuNote(static_cast<NoteId>(_imuQuantizer.current));
    _imuRearmPending = false;
    return;
  }

  // After stillness released a note, the next deliberate movement can retrigger
  // the same quantized pitch without requiring the user to cross a boundary.
  if (moved && _imuRearmPending && _imuQuantizer.current >= 0) {
    triggerImuNote(static_cast<NoteId>(_imuQuantizer.current));
    _imuRearmPending = false;
  }
#else
  (void)nowMs;
#endif
}

void InputController::poll(uint32_t nowMs) {
  pollKeyboard(nowMs);
  pollImu(nowMs);
}

}  // namespace piano
