#pragma once

#include <stdint.h>

namespace piano {

enum class SourceId : uint8_t {
  Da = 0,
  Gou,
  Jiao,
  Ding,
  Dong,
  Ji,
  Count,
};

enum class NoteId : uint8_t {
  C = 0,
  Cs,
  D,
  Ds,
  E,
  F,
  Fs,
  G,
  Gs,
  A,
  As,
  B,
  Count,
};

enum class PianoMode : uint8_t {
  Keyboard = 0,
  Imu,
};

struct ImuQuantizerState {
  int8_t current = -1;
  int8_t candidate = -1;
  uint32_t candidateSinceMs = 0;
};

constexpr float kImuBoundaryHysteresisG = 0.02f;
constexpr uint32_t kImuStableMs = 35;
// IMU 模式下，手部停住一段时间就释放当前音符；阈值略高于 BMI270 的
// 静止噪声，避免设备放在手里时因为抖动一直维持按键状态。
constexpr float kImuMotionThresholdG = 0.035f;
constexpr uint32_t kImuStillTimeoutMs = 700;

struct ImuStillnessState {
  bool initialized = false;
  float anchorAx = 0.0f;
  uint32_t lastMotionMs = 0;
};

inline int clampInt(int value, int low, int high) {
  return value < low ? low : (value > high ? high : value);
}

inline float clampFloat(float value, float low, float high) {
  return value < low ? low : (value > high ? high : value);
}

// Convert accelerometer x-axis gravity to one of twelve semitone regions.
inline int imuNoteForAx(float ax) {
  const float normalized = (clampFloat(ax, -0.6f, 0.6f) + 0.6f) / 1.2f;
  return clampInt(static_cast<int>(normalized * 12.0f), 0, 11);
}

// Returns true only when a new, stable note should be triggered.
inline bool updateImuQuantizer(float ax, uint32_t nowMs,
                               ImuQuantizerState& state) {
  const int8_t next = static_cast<int8_t>(imuNoteForAx(ax));
  if (state.current < 0) {
    state.current = next;
    state.candidate = -1;
    return false;
  }

  // Keep the current note while the signal is within the 0.02 g hysteresis
  // band around either boundary. This prevents hand jitter from retriggering.
  const float currentLow = -0.6f + (static_cast<float>(state.current) / 12.0f) * 1.2f;
  const float currentHigh = -0.6f +
                            (static_cast<float>(state.current + 1) / 12.0f) * 1.2f;
  if (next == state.current ||
      (ax > currentLow - kImuBoundaryHysteresisG &&
       ax < currentHigh + kImuBoundaryHysteresisG)) {
    state.candidate = -1;
    return false;
  }

  if (state.candidate != next) {
    state.candidate = next;
    state.candidateSinceMs = nowMs;
    return false;
  }
  if (static_cast<uint32_t>(nowMs - state.candidateSinceMs) < kImuStableMs) {
    return false;
  }
  state.current = next;
  state.candidate = -1;
  return true;
}

// Returns true when the acceleration has moved far enough from the last
// motion anchor.  This deliberately measures displacement, rather than frame
// to frame derivative, so slow deliberate gestures still count as movement.
inline bool updateImuStillness(float ax, uint32_t nowMs,
                               ImuStillnessState& state) {
  if (!state.initialized) {
    state.initialized = true;
    state.anchorAx = ax;
    state.lastMotionMs = nowMs;
    return true;
  }
  float delta = ax - state.anchorAx;
  if (delta < 0.0f) delta = -delta;
  if (delta < kImuMotionThresholdG) return false;
  state.anchorAx = ax;
  state.lastMotionMs = nowMs;
  return true;
}

inline bool imuStillTimedOut(uint32_t nowMs,
                             const ImuStillnessState& state) {
  return state.initialized &&
         static_cast<uint32_t>(nowMs - state.lastMotionMs) >= kImuStillTimeoutMs;
}

inline const char* sourceName(SourceId source) {
  switch (source) {
    case SourceId::Da: return "da";
    case SourceId::Gou: return "gou";
    case SourceId::Jiao: return "jiao";
    case SourceId::Ding: return "ding";
    case SourceId::Dong: return "dong";
    case SourceId::Ji: return "ji";
    default: return "?";
  }
}

inline const char* modeName(PianoMode mode) {
  return mode == PianoMode::Imu ? "IMU" : "KEY";
}

inline const char* noteName(NoteId note) {
  static constexpr const char* names[] = {
      "C", "C#", "D", "D#", "E", "F",
      "F#", "G", "G#", "A", "A#", "B"};
  const auto index = static_cast<uint8_t>(note);
  return index < static_cast<uint8_t>(NoteId::Count) ? names[index] : "?";
}

}  // namespace piano
