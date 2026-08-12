#pragma once

#include <stdint.h>

#include "audio_assets.h"
#include "piano_core.h"

namespace piano {

constexpr uint8_t kMaxVoices = 8;
constexpr uint16_t kAudioBlockSamples = 256;
constexpr uint8_t kAudioBlockCount = 4;
constexpr uint32_t kAudioBlockPeriodUs =
    (1000000UL * kAudioBlockSamples + kAudioSampleRate / 2) / kAudioSampleRate;
constexpr uint16_t kReleaseCrossfadeSamples = 128;
constexpr uint16_t kSourceCrossfadeSamples = 128;
// 首音与固定周期元音主体之间只做一次很短的过渡；主体本身已在离线阶段
// 做成严格周期，运行时不再把循环尾部动态混回开头。
constexpr uint16_t kAttackSustainCrossfadeSamples = 64;

struct AudioCommand {
  enum class Type : uint8_t {
    NoteOn,
    NoteOff,
    PedalDown,
    PedalUp,
    SetSource,
    SetVolume,
    SetMode,
  };
  Type type = Type::SetMode;
  NoteId note = NoteId::C;
  SourceId source = SourceId::Da;
  PianoMode mode = PianoMode::Keyboard;
  uint8_t value = 0;
};

struct VoiceVisualState {
  bool active = false;
  bool keyDown = false;
  bool sustaining = false;
  bool sustainRequested = false;
  NoteId note = NoteId::C;
  uint8_t level = 0;
};

struct AudioVisualState {
  VoiceVisualState voices[kMaxVoices]{};
  SourceId source = SourceId::Da;
  PianoMode mode = PianoMode::Keyboard;
  uint8_t volume = 180;
  bool pedal = false;
};

class AudioEngine {
 public:
  AudioEngine() = default;

  void begin();
  void stop();

  bool enqueue(const AudioCommand& command);
  void noteOn(NoteId note);
  void noteOff(NoteId note);
  void pedalDown();
  void pedalUp();
  void setSource(SourceId source);
  void setVolume(uint8_t volume);
  void setMode(PianoMode mode);

  // Native builds use update() directly. On ESP32 this method is also useful
  // for diagnostics; the real-time task renders independently of loop().
  void update();
  void copyVisualState(AudioVisualState& state) const;

 private:
  enum class VoiceStage : uint8_t {
    Idle, Attack, OneShot, Sustain, Release
  };
  struct Voice {
    bool active = false;
    bool keyDown = false;
    SourceId source = SourceId::Da;
    NoteId note = NoteId::C;
    VoiceStage stage = VoiceStage::Idle;
    uint32_t phaseQ16 = 0;
    uint32_t incrementQ16 = 1u << 16;
    bool releaseBlendFromLoop = false;
    uint32_t releaseBlendFromPhaseQ16 = 0;
    uint16_t releaseBlendRemaining = 0;
    uint16_t sustainTransitionRemaining = 0;
    uint16_t sustainTransitionTotal = 0;
    uint32_t sustainTransitionPhaseQ16 = 0;
    SourceId crossfadeSource = SourceId::Da;
    uint32_t crossfadePhaseQ16 = 0;
    uint32_t crossfadeIncrementQ16 = 1u << 16;
    uint16_t crossfadeRemaining = 0;
    float level = 0.0f;
    uint32_t startedAt = 0;
  };

  static void renderTaskThunk(void* context);
  void renderTask();
  void processCommands();
  void renderAndSubmit();
  void applyCommand(const AudioCommand& command);
  void triggerNote(NoteId note);
  void releaseNote(NoteId note);
  void releaseSustainedVoices();
  void beginVoiceRelease(Voice& voice);
  int chooseVoiceToSteal() const;
  float renderVoiceSample(Voice& voice);
  static int16_t readSample(const AudioAsset& asset, uint32_t index);
  static float readInterpolatedSample(const AudioAsset& asset, uint32_t phaseQ16);
  static int16_t readLoopSample(const AudioAsset& asset, uint32_t index);
  static float readLoopInterpolatedSample(const AudioAsset& asset,
                                          uint32_t phaseQ16);
  static uint32_t pitchIncrementQ16(const AudioAsset& asset, NoteId note);
  static float renderSustainSample(const AudioAsset& asset, uint32_t& phaseQ16,
                                   uint32_t incrementQ16);

  Voice _voices[kMaxVoices]{};
  int16_t _outputBlocks[kAudioBlockCount][kAudioBlockSamples]{};
  volatile uint8_t _commandHead = 0;
  volatile uint8_t _commandTail = 0;
  AudioCommand _commands[32]{};
  uint8_t _outputBlockIndex = 0;
  SourceId _source = SourceId::Da;
  PianoMode _mode = PianoMode::Keyboard;
  uint8_t _volume = 180;
  bool _pedal = false;
  bool _running = false;
  uint32_t _voiceClock = 0;
#ifdef ARDUINO
  void* _taskHandle = nullptr;
#endif
};

}  // namespace piano
