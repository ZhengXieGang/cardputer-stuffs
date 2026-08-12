#include "audio_engine.h"
#include "input_controller.h"
#include "piano_view.h"

#ifdef ARDUINO
#include <Arduino.h>
#include <M5Cardputer.h>
#include <M5Unified.h>
#if defined(ARDUINO) && defined(PIANO_SILENT_TEST)
#include <stdio.h>
#include <string.h>
#endif
#endif

using namespace piano;

AudioEngine gAudio;
InputController gInput(gAudio);
PianoView gView;

#if defined(ARDUINO) && defined(PIANO_SILENT_TEST)
namespace {
char gSilentCommand[64]{};
uint8_t gSilentCommandLength = 0;
uint32_t gSilentLastStatusMs = 0;

void printSilentStatus(uint32_t nowMs) {
  AudioVisualState state;
  gAudio.copyVisualState(state);
  uint8_t activeVoices = 0;
  for (const auto& voice : state.voices) activeVoices += voice.active ? 1 : 0;
  Serial.printf("PIANO status uptime=%lu source=%s mode=%s volume=%u pedal=%u voices=%u\n",
                static_cast<unsigned long>(nowMs), sourceName(state.source),
                modeName(state.mode), state.volume, state.pedal ? 1 : 0, activeVoices);
}

void handleSilentCommand(char* command, uint32_t nowMs) {
  int value = 0;
  if (strcmp(command, "status") == 0) {
    printSilentStatus(nowMs);
  } else if (strcmp(command, "burst") == 0) {
    for (uint8_t i = 0; i < 12; ++i) gAudio.noteOn(static_cast<NoteId>(i));
    Serial.println("PIANO command burst queued=12");
  } else if (sscanf(command, "note %d", &value) == 1 && value >= 0 && value < 12) {
    gAudio.noteOn(static_cast<NoteId>(value));
    InputEvent event;
    event.type = InputEventType::NoteOn;
    event.note = static_cast<NoteId>(value);
    event.source = gInput.source();
    gView.onInputEvent(event, nowMs);
    Serial.printf("PIANO command note_on=%d\n", value);
  } else if (sscanf(command, "off %d", &value) == 1 && value >= 0 && value < 12) {
    gAudio.noteOff(static_cast<NoteId>(value));
    Serial.printf("PIANO command note_off=%d\n", value);
  } else if (sscanf(command, "source %d", &value) == 1 && value >= 0 && value < 6) {
    gAudio.setSource(static_cast<SourceId>(value));
    Serial.printf("PIANO command source=%d\n", value);
  } else if (sscanf(command, "volume %d", &value) == 1 && value >= 0 && value <= 255) {
    gAudio.setVolume(static_cast<uint8_t>(value));
    Serial.printf("PIANO command volume=%d (output muted)\n", value);
  } else if (strcmp(command, "pedal 1") == 0) {
    gAudio.pedalDown();
    Serial.println("PIANO command pedal=1");
  } else if (strcmp(command, "pedal 0") == 0) {
    gAudio.pedalUp();
    Serial.println("PIANO command pedal=0");
  } else if (strcmp(command, "mode key") == 0) {
    gAudio.setMode(PianoMode::Keyboard);
    Serial.println("PIANO command mode=KEY");
  } else if (strcmp(command, "mode imu") == 0) {
    gAudio.setMode(PianoMode::Imu);
    Serial.println("PIANO command mode=IMU");
  } else if (strcmp(command, "help") == 0) {
    Serial.println("PIANO commands: status | burst | note N | off N | source N | volume N | pedal 0/1 | mode key/imu");
  } else {
    Serial.println("PIANO error unknown_command");
  }
}

void pollSilentSerial(uint32_t nowMs) {
  while (Serial.available() > 0) {
    const char incoming = static_cast<char>(Serial.read());
    if (incoming == '\r' || incoming == '\n') {
      if (gSilentCommandLength > 0) {
        gSilentCommand[gSilentCommandLength] = '\0';
        handleSilentCommand(gSilentCommand, nowMs);
        gSilentCommandLength = 0;
      }
    } else if (gSilentCommandLength + 1 < sizeof(gSilentCommand)) {
      gSilentCommand[gSilentCommandLength++] = incoming;
    }
  }
}
}
#endif

void setup() {
#ifdef ARDUINO
  auto config = M5.config();
  M5Cardputer.begin(config);
  M5.Display.setRotation(1);
  M5.Display.setBrightness(96);
#if defined(ARDUINO) && defined(PIANO_SILENT_TEST)
  Serial.begin(115200);
  delay(100);
  Serial.println("PIANO silent-test boot");
#endif
#endif
  gAudio.begin();
  gInput.begin();
  gView.begin();
}

void loop() {
#ifdef ARDUINO
  M5Cardputer.update();
#endif
  const uint32_t now =
#ifdef ARDUINO
      millis();
#else
      0;
#endif
  gInput.poll(now);
#if defined(ARDUINO) && defined(PIANO_SILENT_TEST)
  pollSilentSerial(now);
#endif

  InputEvent event;
  while (gInput.popEvent(event)) gView.onInputEvent(event, now);

  // On-device rendering is driven by the audio task; native builds call the
  // same method so host-side state-machine tests remain deterministic.
  gAudio.update();
  AudioVisualState visual;
  gAudio.copyVisualState(visual);
  gView.update(now, visual);

#if defined(ARDUINO) && defined(PIANO_SILENT_TEST)
  if (now - gSilentLastStatusMs >= 1000) {
    gSilentLastStatusMs = now;
    printSilentStatus(now);
  }
#endif

#ifdef ARDUINO
  delay(1);
#endif
}
