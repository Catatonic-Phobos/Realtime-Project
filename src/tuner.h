#pragma once
// Pitch detector for the display's TUNER (YIN). Runs on the GUI thread over a
// copy of the signal; it is never part of the audio path.
#include <cstddef>

struct TunerReading {
    bool  valid = false;
    float hz = 0.0f;
    int   midiNote = 0;     // nearest equal-tempered note (A4 = 69)
    float cents = 0.0f;     // -50 .. +50 from that note
};

// Raw samples the analysis wants for a given sample rate (ring must hold it).
size_t TunerSamplesNeeded(unsigned sampleRate);

// `x` holds the most recent TunerSamplesNeeded() samples, oldest first.
TunerReading TunerAnalyze(const float* x, size_t n, unsigned sampleRate);

// "C", "C#", ... and the octave number (C4 = middle C)
const wchar_t* TunerNoteName(int midiNote);
int TunerOctave(int midiNote);
