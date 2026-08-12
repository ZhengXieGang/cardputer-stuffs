#include "audio_engine.h"

#include <math.h>
#include <string.h>

#ifdef ARDUINO
#include <Arduino.h>
#include <M5Unified.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <pgmspace.h>
#include "esp_timer.h"
#endif

namespace piano {
namespace {
constexpr int32_t kVoiceAttenuationQ15 = 5898;  // 0.18, leaves polyphonic headroom.
constexpr uint32_t kPhaseOne = 1u << 16;
constexpr float kPianoNoteFrequencyHz[12] = {
    261.625565f, 277.182631f, 293.664768f, 311.126984f,
    329.627557f, 349.228231f, 369.994423f, 391.995436f,
    415.304698f, 440.000000f, 466.163762f, 493.883301f};
#ifdef PIANO_SILENT_TEST
constexpr bool kSilentTest = true;
#else
constexpr bool kSilentTest = false;
#endif

const AudioAsset& pitchedAsset(SourceId source, NoteId note) {
  const uint8_t index =
      static_cast<uint8_t>(source) * static_cast<uint8_t>(NoteId::Count) +
      static_cast<uint8_t>(note);
  return kPitchedAssets[index];
}
}

void AudioEngine::begin() {
  _running = true;
#ifdef ARDUINO
  M5.Speaker.begin();
  M5.Speaker.setVolume(kSilentTest ? 0 : _volume);
  xTaskCreatePinnedToCore(
      [](void* context) {
        static_cast<AudioEngine*>(context)->renderTask();
        vTaskDelete(nullptr);
      },
      "piano_audio", 6144, this, 4,
      reinterpret_cast<TaskHandle_t*>(&_taskHandle), 0);
#endif
}

void AudioEngine::stop() {
  _running = false;
#ifdef ARDUINO
  M5.Speaker.stop();
#endif
  for (auto& voice : _voices) voice = Voice{};
}

bool AudioEngine::enqueue(const AudioCommand& command) {
  const uint8_t head = _commandHead;
  const uint8_t next = static_cast<uint8_t>((head + 1) % 32);
  if (next == _commandTail) return false;
  _commands[head] = command;
  _commandHead = next;
  return true;
}

void AudioEngine::noteOn(NoteId note) {
  enqueue(AudioCommand{AudioCommand::Type::NoteOn, note});
}

void AudioEngine::noteOff(NoteId note) {
  enqueue(AudioCommand{AudioCommand::Type::NoteOff, note});
}

void AudioEngine::pedalDown() {
  enqueue(AudioCommand{AudioCommand::Type::PedalDown});
}

void AudioEngine::pedalUp() {
  enqueue(AudioCommand{AudioCommand::Type::PedalUp});
}

void AudioEngine::setSource(SourceId source) {
  AudioCommand command;
  command.type = AudioCommand::Type::SetSource;
  command.source = source;
  enqueue(command);
}

void AudioEngine::setVolume(uint8_t volume) {
  AudioCommand command;
  command.type = AudioCommand::Type::SetVolume;
  command.value = volume;
  enqueue(command);
}

void AudioEngine::setMode(PianoMode mode) {
  AudioCommand command;
  command.type = AudioCommand::Type::SetMode;
  command.mode = mode;
  enqueue(command);
}

void AudioEngine::update() {
#ifndef ARDUINO
  processCommands();
  if (_running) renderAndSubmit();
#endif
}

void AudioEngine::renderTaskThunk(void* context) {
  static_cast<AudioEngine*>(context)->renderTask();
}

void AudioEngine::renderTask() {
#ifdef ARDUINO
  int64_t nextDeadlineUs = esp_timer_get_time();
  while (_running) {
    processCommands();
    renderAndSubmit();
    nextDeadlineUs += kAudioBlockPeriodUs;
    const int64_t nowUs = esp_timer_get_time();
    const int64_t remainingUs = nextDeadlineUs - nowUs;
    if (remainingUs > 1000) {
      // Leave the final sub-millisecond for a precise timer wait.  Sleeping
      // for a whole FreeRTOS tick here would make every 11.6 ms block take
      // about 12 ms, slowly draining the Speaker_Class queue until a gap is
      // heard as a periodic sustain stutter.
      const uint32_t sleepUs = static_cast<uint32_t>(remainingUs - 500);
      vTaskDelay(pdMS_TO_TICKS(sleepUs / 1000));
    } else if (remainingUs > 0) {
      while (esp_timer_get_time() < nextDeadlineUs) taskYIELD();
    } else {
      // Rendering missed the deadline.  Drop the stale deadline instead of
      // emitting a burst of catch-up blocks; the speaker queue already holds
      // the previous samples and this keeps the stream monotonic.
      nextDeadlineUs = esp_timer_get_time();
      taskYIELD();
    }
    const int64_t afterWaitUs = esp_timer_get_time();
    if (afterWaitUs < nextDeadlineUs) {
      while (esp_timer_get_time() < nextDeadlineUs) taskYIELD();
    } else if (afterWaitUs > nextDeadlineUs) {
      nextDeadlineUs = afterWaitUs;
    }
  }
#endif
}

void AudioEngine::processCommands() {
  while (_commandTail != _commandHead) {
    const AudioCommand command = _commands[_commandTail];
    _commandTail = static_cast<uint8_t>((_commandTail + 1) % 32);
    applyCommand(command);
  }
}

void AudioEngine::applyCommand(const AudioCommand& command) {
  switch (command.type) {
    case AudioCommand::Type::NoteOn: triggerNote(command.note); break;
    case AudioCommand::Type::NoteOff: releaseNote(command.note); break;
    case AudioCommand::Type::PedalDown: _pedal = true; break;
    case AudioCommand::Type::PedalUp:
      _pedal = false;
      releaseSustainedVoices();
      break;
    case AudioCommand::Type::SetSource:
      if (command.source != _source) {
        _source = command.source;
        for (auto& voice : _voices) {
          if (!voice.active || !voice.keyDown || voice.stage == VoiceStage::Release) {
            continue;
          }
          // Keep the held pitch alive and crossfade into the new timbre's
          // sustain body.  This avoids restarting the consonant attack when Z/N
          // is changed while an A/J piano key is still held.
          const AudioAsset& nextAsset =
              pitchedAsset(command.source, voice.note);
          voice.crossfadeSource = command.source;
          voice.crossfadePhaseQ16 = 0;  // loop buffer starts at phase 0
          voice.crossfadeIncrementQ16 = pitchIncrementQ16(nextAsset, voice.note);
          voice.crossfadeRemaining = kSourceCrossfadeSamples;
        }
      }
      break;
    case AudioCommand::Type::SetVolume:
      _volume = static_cast<uint8_t>(clampInt(command.value, 0, 255));
#ifdef ARDUINO
      M5.Speaker.setVolume(kSilentTest ? 0 : _volume);
#endif
      break;
    case AudioCommand::Type::SetMode: _mode = command.mode; break;
  }
}

void AudioEngine::triggerNote(NoteId note) {
  // A retriggered key must replace its previous same-pitch voice.  With Ctrl
  // held, the old voice would otherwise remain in the sustain loop because a
  // normal NoteOff is intentionally deferred by the pedal.
  for (auto& oldVoice : _voices) {
    if (!oldVoice.active || oldVoice.note != note ||
        oldVoice.stage == VoiceStage::Release) {
      continue;
    }
    oldVoice.keyDown = false;
    beginVoiceRelease(oldVoice);
  }
  const int index = chooseVoiceToSteal();
  if (index < 0) return;
  Voice& voice = _voices[index];
  voice = Voice{};
  voice.active = true;
  voice.keyDown = true;
  voice.source = _source;  // Snapshot source: changing source never alters old voices.
  voice.note = note;
  voice.stage = VoiceStage::Attack;
  voice.phaseQ16 = 0;
  voice.incrementQ16 = pitchIncrementQ16(
      pitchedAsset(voice.source, note), note);
  voice.level = 1.0f;
  voice.startedAt = ++_voiceClock;
}

void AudioEngine::releaseNote(NoteId note) {
  // Release every held instance of a note, which also handles a quick retrigger
  // where the same keyboard key has two overlapping voices.
  for (auto& voice : _voices) {
    if (!voice.active || voice.note != note || !voice.keyDown) continue;
    voice.keyDown = false;
    if (!_pedal) beginVoiceRelease(voice);
  }
}

void AudioEngine::releaseSustainedVoices() {
  for (auto& voice : _voices) {
    // Ctrl is the explicit gate for the looping sustain body.  Releasing it
    // therefore ends every voice that is currently looping, even if its piano
    // key is still physically held.
    if (!voice.active ||
        (voice.stage != VoiceStage::Sustain &&
         !(voice.stage == VoiceStage::Attack &&
           voice.sustainTransitionRemaining > 0))) {
      continue;
    }
    beginVoiceRelease(voice);
  }
}

void AudioEngine::beginVoiceRelease(Voice& voice) {
  if (!voice.active || voice.stage == VoiceStage::Release) return;
  const AudioAsset& asset = pitchedAsset(voice.source, voice.note);
  // Keep a short piece of the currently sounding material and overlap it with
  // the one-shot tail.  Jumping straight to releaseStart is another audible
  // discontinuity, especially when a loop is being pitch-shifted.
  if (voice.stage == VoiceStage::Sustain) {
    voice.releaseBlendFromLoop = true;
  } else {
    voice.releaseBlendFromLoop = false;
  }
  voice.releaseBlendFromPhaseQ16 = voice.phaseQ16;
  voice.releaseBlendRemaining = kReleaseCrossfadeSamples;
  voice.sustainTransitionRemaining = 0;
  voice.sustainTransitionTotal = 0;
  voice.crossfadeRemaining = 0;
  voice.phaseQ16 = asset.releaseStart * kPhaseOne;
  voice.stage = VoiceStage::Release;
}

int AudioEngine::chooseVoiceToSteal() const {
  for (uint8_t i = 0; i < kMaxVoices; ++i) {
    if (!_voices[i].active) return i;
  }
  int best = -1;
  for (uint8_t i = 0; i < kMaxVoices; ++i) {
    const Voice& voice = _voices[i];
    if (voice.stage != VoiceStage::Release) continue;
    if (best < 0 || voice.level < _voices[best].level ||
        (voice.level == _voices[best].level && voice.startedAt < _voices[best].startedAt)) {
      best = i;
    }
  }
  if (best >= 0) return best;
  for (uint8_t i = 0; i < kMaxVoices; ++i) {
    const Voice& voice = _voices[i];
    if (voice.stage != VoiceStage::Sustain) continue;
    if (best < 0 || voice.startedAt < _voices[best].startedAt) best = i;
  }
  return best >= 0 ? best : 0;
}

int16_t AudioEngine::readSample(const AudioAsset& asset, uint32_t index) {
  if (index >= asset.sampleCount) index = asset.sampleCount - 1;
#ifdef ARDUINO
  return static_cast<int16_t>(pgm_read_word(&asset.samples[index]));
#else
  return asset.samples[index];
#endif
}

int16_t AudioEngine::readLoopSample(const AudioAsset& asset, uint32_t index) {
  const uint32_t period = asset.sustainPeriodSamples;
  if (period == 0) return 0;
  index %= period;
#ifdef ARDUINO
  return static_cast<int16_t>(pgm_read_word(&asset.loopSamples[index]));
#else
  return asset.loopSamples[index];
#endif
}

float AudioEngine::readInterpolatedSample(const AudioAsset& asset, uint32_t phaseQ16) {
  const uint32_t index = phaseQ16 >> 16;
  const float fraction = static_cast<float>(phaseQ16 & 0xFFFFu) / kPhaseOne;
  const uint32_t next = index + 1 < asset.sampleCount ? index + 1 : index;
  return static_cast<float>(readSample(asset, index)) * (1.0f - fraction) +
         static_cast<float>(readSample(asset, next)) * fraction;
}

float AudioEngine::readLoopInterpolatedSample(const AudioAsset& asset,
                                              uint32_t phaseQ16) {
  const uint32_t period = asset.sustainPeriodSamples;
  if (period == 0) return 0.0f;
  const uint32_t index = (phaseQ16 >> 16) % period;
  const float fraction = static_cast<float>(phaseQ16 & 0xFFFFu) / kPhaseOne;
  const uint32_t next = (index + 1) % period;
  return static_cast<float>(readLoopSample(asset, index)) * (1.0f - fraction) +
         static_cast<float>(readLoopSample(asset, next)) * fraction;
}

uint32_t AudioEngine::pitchIncrementQ16(const AudioAsset& asset, NoteId note) {
  const uint8_t noteIndex = static_cast<uint8_t>(note);
  if (noteIndex >= 12 || asset.baseFrequencyHz == 0) return kPhaseOne;
  const float ratio = kPianoNoteFrequencyHz[noteIndex] /
                      static_cast<float>(asset.baseFrequencyHz);
  const float phase = ratio * static_cast<float>(kPhaseOne);
  // Avoid pathological phase steps if a future asset has bad pitch metadata.
  return static_cast<uint32_t>(clampFloat(phase, 0.10f * kPhaseOne,
                                          4.0f * kPhaseOne) + 0.5f);
}

float AudioEngine::renderSustainSample(const AudioAsset& asset,
                                       uint32_t& phaseQ16,
                                       uint32_t incrementQ16) {
  const float value = readLoopInterpolatedSample(asset, phaseQ16);
  phaseQ16 += incrementQ16;
  return value;
}

float AudioEngine::renderVoiceSample(Voice& voice) {
  const AudioAsset& asset = pitchedAsset(voice.source, voice.note);
  if (asset.sampleCount < 2) {
    voice.active = false;
    return 0.0f;
  }

  if ((voice.stage == VoiceStage::Release ||
       voice.stage == VoiceStage::OneShot) &&
      voice.phaseQ16 >= (asset.sampleCount - 1) * kPhaseOne) {
    voice.active = false;
    return 0.0f;
  }

  float value = 0.0f;
  bool sampleRendered = false;
  if (voice.stage == VoiceStage::Attack) {
    const uint32_t attackEndQ16 = asset.attackEnd * kPhaseOne;
    if (_pedal && voice.sustainTransitionRemaining == 0 &&
        voice.phaseQ16 < attackEndQ16) {
      const uint32_t distanceQ16 = attackEndQ16 - voice.phaseQ16;
      const uint32_t blendSpanQ16 =
          static_cast<uint32_t>(kAttackSustainCrossfadeSamples) *
          voice.incrementQ16;
      if (distanceQ16 <= blendSpanQ16) {
        uint32_t transitionSamples =
            (distanceQ16 + voice.incrementQ16 - 1) / voice.incrementQ16;
        transitionSamples = clampInt(
            static_cast<int>(transitionSamples), 1,
            kAttackSustainCrossfadeSamples);
        voice.sustainTransitionRemaining =
            static_cast<uint16_t>(transitionSamples);
        voice.sustainTransitionTotal =
            static_cast<uint16_t>(transitionSamples);
        voice.sustainTransitionPhaseQ16 = 0;  // loop buffer phase
      }
    }

    if (voice.sustainTransitionRemaining > 0) {
      const float attackSample = readInterpolatedSample(asset, voice.phaseQ16);
      const float sustainSample = renderSustainSample(
          asset, voice.sustainTransitionPhaseQ16, voice.incrementQ16);
      const float progress =
          static_cast<float>(voice.sustainTransitionTotal -
                             voice.sustainTransitionRemaining) /
          static_cast<float>(voice.sustainTransitionTotal > 1
                                 ? voice.sustainTransitionTotal - 1
                                 : 1);
      const float angle = progress * 1.57079632679f;
      value = attackSample * cosf(angle) + sustainSample * sinf(angle);
      --voice.sustainTransitionRemaining;
      if (voice.sustainTransitionRemaining == 0) {
        voice.stage = VoiceStage::Sustain;
        voice.phaseQ16 = voice.sustainTransitionPhaseQ16;
      } else {
        voice.phaseQ16 += voice.incrementQ16;
      }
      sampleRendered = true;
    } else if (voice.phaseQ16 < attackEndQ16) {
      // Keep emitting the original onset until the transition window is
      // reached.  This branch is intentionally separate from the handoff:
      // otherwise the first sample would jump straight to the vowel loop.
      value = readInterpolatedSample(asset, voice.phaseQ16);
      voice.phaseQ16 += voice.incrementQ16;
      sampleRendered = true;
    } else {
      // Without Ctrl, a held piano key is a one-shot pronunciation: keep
      // playing the untouched original recording to its end.  Ctrl held at
      // this exact boundary instead enters the fixed-period sustain loop.
      if (_pedal) {
        voice.stage = VoiceStage::Sustain;
        voice.phaseQ16 = 0;
      } else {
        voice.stage = VoiceStage::OneShot;
      }
    }
  }

  if (!sampleRendered && voice.stage == VoiceStage::OneShot) {
    // Full untouched one-shot: the recording plays linearly all the way to
    // its natural end, then the voice is released.
    value = readInterpolatedSample(asset, voice.phaseQ16);
    voice.phaseQ16 += voice.incrementQ16;
    sampleRendered = true;
  } else if (!sampleRendered && voice.stage == VoiceStage::Sustain) {
    value = renderSustainSample(asset, voice.phaseQ16, voice.incrementQ16);
    sampleRendered = true;
  } else if (!sampleRendered) {
    const float releaseSample = readInterpolatedSample(asset, voice.phaseQ16);
    if (voice.releaseBlendRemaining > 0) {
      const float progress =
          1.0f - static_cast<float>(voice.releaseBlendRemaining) /
                       static_cast<float>(kReleaseCrossfadeSamples);
      const float angle = progress * 1.57079632679f;
      const float oldSample = voice.releaseBlendFromLoop
                                  ? readLoopInterpolatedSample(
                                        asset, voice.releaseBlendFromPhaseQ16)
                                  : readInterpolatedSample(
                                        asset, voice.releaseBlendFromPhaseQ16);
      value = oldSample * cosf(angle) + releaseSample * sinf(angle);
      voice.releaseBlendFromPhaseQ16 += voice.incrementQ16;
      --voice.releaseBlendRemaining;
    } else {
      value = releaseSample;
    }
    voice.phaseQ16 += voice.incrementQ16;
    sampleRendered = true;
  }

  if (voice.crossfadeRemaining > 0 && voice.stage != VoiceStage::Release) {
    const AudioAsset& nextAsset =
        pitchedAsset(voice.crossfadeSource, voice.note);
    const float nextValue = renderSustainSample(nextAsset,
                                                voice.crossfadePhaseQ16,
                                                voice.crossfadeIncrementQ16);
    const float progress =
        1.0f - static_cast<float>(voice.crossfadeRemaining) /
                     static_cast<float>(kSourceCrossfadeSamples);
    const float angle = progress * 1.57079632679f;
    value = value * cosf(angle) + nextValue * sinf(angle);
    --voice.crossfadeRemaining;
    if (voice.crossfadeRemaining == 0) {
      voice.source = voice.crossfadeSource;
      voice.phaseQ16 = voice.crossfadePhaseQ16;
      voice.incrementQ16 = voice.crossfadeIncrementQ16;
      voice.stage = VoiceStage::Sustain;
      voice.sustainTransitionRemaining = 0;
      voice.sustainTransitionTotal = 0;
    }
  }
  if (voice.stage == VoiceStage::Release) {
    // A short exponential fade avoids a click if the release marker is close
    // to the end of a sample.
    const float remaining = static_cast<float>(asset.sampleCount) -
                            static_cast<float>(voice.phaseQ16) / kPhaseOne;
    const float total = static_cast<float>(asset.sampleCount - asset.releaseStart);
    voice.level *= 0.9995f;
    if (total > 0.0f) voice.level = fminf(voice.level, remaining / total);
  }
  return value * voice.level;
}

void AudioEngine::renderAndSubmit() {
  int16_t* block = _outputBlocks[_outputBlockIndex];
  for (uint16_t sample = 0; sample < kAudioBlockSamples; ++sample) {
    int32_t mixed = 0;
    for (auto& voice : _voices) {
      if (voice.active) {
        mixed += static_cast<int32_t>(renderVoiceSample(voice));
      }
    }
    const int64_t scaled = static_cast<int64_t>(mixed) * _volume * kVoiceAttenuationQ15 /
                           (255LL * 32768LL);
    const int32_t limited = scaled > 32767 ? 32767 : (scaled < -32768 ? -32768 : scaled);
    block[sample] = static_cast<int16_t>(limited);
  }
#ifdef ARDUINO
  // playRaw is M5Unified's asynchronous PCM path. Four preallocated blocks
  // let the speaker DMA queue run without a per-note stream or heap activity.
  // Keep one virtual channel for the continuous stream. M5Unified waits for
  // the channel's double-buffer slot when stop_current_sound is false, which
  // gives us a gap-free handoff and keeps command-to-audio latency bounded by
  // one 256-sample block.
  if (!kSilentTest) {
    M5.Speaker.playRaw(block, kAudioBlockSamples, kAudioSampleRate, false, 1, 0, false);
  }
#endif
  _outputBlockIndex = static_cast<uint8_t>((_outputBlockIndex + 1) % kAudioBlockCount);
}

void AudioEngine::copyVisualState(AudioVisualState& state) const {
  state.source = _source;
  state.mode = _mode;
  state.volume = _volume;
  state.pedal = _pedal;
  for (uint8_t i = 0; i < kMaxVoices; ++i) {
    state.voices[i].active = _voices[i].active;
    state.voices[i].keyDown = _voices[i].keyDown;
    state.voices[i].sustaining =
        _voices[i].active && _voices[i].stage == VoiceStage::Sustain;
    // Expose the pedal gate immediately, including during the short attack
    // section before the voice reaches its periodic sustain body.  The view
    // uses this edge to start the material animation without waiting for an
    // audio-stage transition.
    state.voices[i].sustainRequested =
        _pedal && _voices[i].active && _voices[i].stage != VoiceStage::Release;
    state.voices[i].note = _voices[i].note;
    state.voices[i].level = static_cast<uint8_t>(clampInt(static_cast<int>(_voices[i].level * 255.0f), 0, 255));
  }
}

}  // namespace piano
