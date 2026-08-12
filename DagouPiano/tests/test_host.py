#!/usr/bin/env python3
"""Host-side checks for the audio assets and pure input math."""

from __future__ import annotations

import importlib.util
import math
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def load_preprocessor():
    spec = importlib.util.spec_from_file_location(
        "preprocess_audio", ROOT / "tools" / "preprocess_audio.py")
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class PianoHostTests(unittest.TestCase):
    def test_wav_sources_and_processed_assets(self):
        module = load_preprocessor()
        for name in module.SOURCE_NAMES:
            source, rate = module.read_pcm(ROOT / "sound" / f"{name}.wav")
            pcm, markers, loop = module.make_asset(name, source, rate)
            self.assertEqual(rate, 44100)
            self.assertGreater(len(pcm), 2)
            self.assertEqual(len(pcm) % 1, 0)
            self.assertEqual(markers[0], markers[1])
            self.assertLess(markers[1], markers[2])
            self.assertLessEqual(markers[2], len(pcm))
            self.assertLess(markers[2], markers[3])
            self.assertGreaterEqual(markers[2] - markers[1], 192)
            period = module.SUSTAIN_CONFIG[name][2]
            self.assertEqual(markers[4], period)
            self.assertEqual(len(loop), period)
            self.assertTrue(all(-32768 <= sample <= 32767 for sample in loop))
            self.assertGreaterEqual(len(pcm) - markers[2], 256)
            self.assertGreaterEqual(markers[5], 300)
            self.assertLessEqual(markers[5], 550)
            self.assertTrue(all(-32768 <= sample <= 32767 for sample in pcm))
            # The one-shot PCM must be the untouched original recording; the
            # synthetic periodic cycle is stored separately in `loop`.
            source_22050 = module.resample_linear(source, rate)
            peak = max((abs(v) for v in source_22050), default=0.0)
            gain = min(module.TARGET_PEAK / peak, 1.0) if peak > 0.0 else 0.0
            expected = [max(-32768, min(32767, round(v * gain * 32767.0)))
                        for v in source_22050]
            self.assertEqual(markers[3], len(pcm))
            self.assertEqual(pcm, expected)

    def test_pitched_assets_metadata(self):
        source = r'''
          #define private public
          #include "audio_engine.h"
          #undef private
          #include <cassert>
          #include <cmath>
          using namespace piano;
          int main() {
            const float noteFreqs[12] = {
                261.625565f, 277.182631f, 293.664768f, 311.126984f,
                329.627557f, 349.228231f, 369.994423f, 391.995436f,
                415.304698f, 440.000000f, 466.163762f, 493.883301f};
            assert(kAudioAssetCount == 6 * 12);
            for (int source = 0; source < 6; ++source) {
              uint32_t referenceCount = 0;
              for (int note = 0; note < 12; ++note) {
                const AudioAsset& asset = kPitchedAssets[source * 12 + note];
                assert(std::fabs(static_cast<float>(asset.baseFrequencyHz) -
                                 noteFreqs[note]) < 1.5f);
                assert(asset.sustainPeriodSamples ==
                       static_cast<uint16_t>(
                           std::lround(22050.0f / noteFreqs[note])));
                if (note == 0) {
                  referenceCount = asset.sampleCount;
                } else {
                  const uint32_t minCount = referenceCount * 97 / 100;
                  const uint32_t maxCount =
                      (referenceCount * 103 + 99) / 100;
                  assert(asset.sampleCount >= minCount &&
                         asset.sampleCount <= maxCount);
                }
                const float ratio = AudioEngine::pitchIncrementQ16(
                    asset, static_cast<NoteId>(note)) / 65536.0f;
                assert(std::fabs(ratio - 1.0f) < 0.002f);
              }
            }
            return 0;
          }
        '''
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "pitch_test"
            result = subprocess.run(
                ["g++", "-std=c++17", "-I", str(ROOT / "include"),
                 str(ROOT / "src" / "audio_engine.cpp"), "-x", "c++", "-",
                 "-o", str(binary)], input=source, text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)

    def test_keyboard_modifier_normalization(self):
        source = r'''
          #define private public
          #include "input_controller.h"
          #undef private
          #include <cassert>
          using namespace piano;
          int main() {
            assert(InputController::normalizeKey('a') == 'a');
            assert(InputController::normalizeKey('A') == 'a');
            assert(InputController::normalizeKey('Z') == 'z');
            assert(InputController::normalizeKey('[') == '[');
            return 0;
          }
        '''
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "keyboard_test"
            result = subprocess.run(
                ["g++", "-std=c++17", "-I", str(ROOT / "include"),
                 str(ROOT / "src" / "audio_engine.cpp"),
                 str(ROOT / "src" / "input_controller.cpp"), "-x", "c++", "-",
                 "-o", str(binary)], input=source, text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)

    def test_core_mapping_and_imu_hysteresis(self):
        source = r'''
          #include "piano_core.h"
          #include <cassert>
          using namespace piano;
          int main() {
            assert(imuNoteForAx(-0.6f) == 0);
            assert(imuNoteForAx(0.6f) == 11);
            assert(imuNoteForAx(-1.0f) == 0);
            assert(imuNoteForAx(1.0f) == 11);
            ImuQuantizerState q;
            assert(!updateImuQuantizer(-0.6f, 0, q));
            assert(q.current == 0);
            assert(!updateImuQuantizer(0.01f, 1, q));
            assert(!updateImuQuantizer(0.03f, 2, q));
            assert(!updateImuQuantizer(0.03f, 35, q));
            assert(updateImuQuantizer(0.03f, 38, q));
            assert(q.current == 6);
            ImuStillnessState still;
            assert(updateImuStillness(0.0f, 0, still));
            assert(!updateImuStillness(0.02f, 200, still));
            assert(!imuStillTimedOut(699, still));
            assert(imuStillTimedOut(700, still));
            assert(updateImuStillness(0.05f, 701, still));
            assert(!imuStillTimedOut(701, still));
            return 0;
          }
        '''
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "core_test"
            result = subprocess.run(
                ["g++", "-std=c++17", "-I", str(ROOT / "include"), "-x", "c++", "-", "-o", str(binary)],
                input=source, text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)

    def test_audio_engine_voice_limit(self):
        source = r'''
          #include "audio_engine.h"
          #include <cassert>
          using namespace piano;
          int main() {
            AudioEngine audio;
            audio.begin();
            for (int i = 0; i < 12; ++i) {
              audio.noteOn(static_cast<NoteId>(i % 12));
            }
            audio.update();
            AudioVisualState state;
            audio.copyVisualState(state);
            int active = 0;
            for (const auto& voice : state.voices) active += voice.active ? 1 : 0;
            assert(active == 8);
            audio.pedalDown();
            audio.noteOff(NoteId::C);
            audio.update();
            audio.pedalUp();
            audio.update();
            return 0;
          }
        '''
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "audio_test"
            result = subprocess.run(
                ["g++", "-std=c++17", "-I", str(ROOT / "include"),
                 str(ROOT / "src" / "audio_engine.cpp"), "-x", "c++", "-",
                 "-o", str(binary)], input=source, text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)

    def test_attack_is_played_and_ctrl_gates_sustain(self):
        source = r'''
          #define private public
          #include "audio_engine.h"
          #undef private
          #include <cassert>
          #include <cmath>
          using namespace piano;
          int main() {
            AudioEngine oneShot;
            oneShot.begin();
            oneShot.triggerNote(NoteId::C);
            AudioEngine::Voice& oneShotVoice = oneShot._voices[0];
            const AudioAsset& asset = kPitchedAssets[0];
            const uint32_t initialPhase = oneShotVoice.phaseQ16;
            const float first = oneShot.renderVoiceSample(oneShotVoice);
            assert(std::isfinite(first));
            assert(oneShotVoice.stage == AudioEngine::VoiceStage::Attack);
            assert(oneShotVoice.phaseQ16 > initialPhase);
            bool enteredOneShot = false;
            int guard = 0;
            for (; guard < 20000 && oneShotVoice.active; ++guard) {
              oneShot.renderVoiceSample(oneShotVoice);
              if (oneShotVoice.stage == AudioEngine::VoiceStage::OneShot) {
                enteredOneShot = true;
              }
            }
            assert(enteredOneShot);
            assert(!oneShotVoice.active);
            assert(guard < 20000);
            assert(oneShotVoice.phaseQ16 >=
                   (asset.sampleCount - 1) * (1u << 16));

            AudioEngine pedal;
            pedal.begin();
            pedal._pedal = true;
            pedal.triggerNote(NoteId::C);
            AudioEngine::Voice& pedalVoice = pedal._voices[0];
            bool enteredSustain = false;
            for (int i = 0; i < 10000; ++i) {
              pedal.renderVoiceSample(pedalVoice);
              if (pedalVoice.stage == AudioEngine::VoiceStage::Sustain) {
                enteredSustain = true;
                break;
              }
            }
            assert(enteredSustain);
            AudioCommand pedalUp;
            pedalUp.type = AudioCommand::Type::PedalUp;
            pedal.applyCommand(pedalUp);
            assert(pedalVoice.stage == AudioEngine::VoiceStage::Release);

            AudioEngine retrigger;
            retrigger.begin();
            retrigger._pedal = true;
            retrigger.triggerNote(NoteId::C);
            AudioEngine::Voice& oldVoice = retrigger._voices[0];
            for (int i = 0; i < 10000 && oldVoice.stage != AudioEngine::VoiceStage::Sustain; ++i) {
              retrigger.renderVoiceSample(oldVoice);
            }
            assert(oldVoice.stage == AudioEngine::VoiceStage::Sustain);
            retrigger.triggerNote(NoteId::C);
            for (auto& voice : retrigger._voices) {
              if (&voice == &oldVoice || !voice.active || voice.note != NoteId::C) continue;
              for (int i = 0; i < 10000 && voice.stage != AudioEngine::VoiceStage::Sustain; ++i) {
                retrigger.renderVoiceSample(voice);
              }
            }
            int sustainCount = 0;
            int releaseCount = 0;
            for (const auto& voice : retrigger._voices) {
              if (!voice.active || voice.note != NoteId::C) continue;
              sustainCount += voice.stage == AudioEngine::VoiceStage::Sustain;
              releaseCount += voice.stage == AudioEngine::VoiceStage::Release;
            }
            assert(sustainCount == 1);
            assert(releaseCount == 1);
            return 0;
          }
        '''
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "pedal_gate_test"
            result = subprocess.run(
                ["g++", "-std=c++17", "-I", str(ROOT / "include"),
                 str(ROOT / "src" / "audio_engine.cpp"), "-x", "c++", "-",
                 "-o", str(binary)], input=source, text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
