/*
 * AudioAnalyzer.h - Native C++ DSP analyzer for verification, reference stems & FX diffing
 *
 * Copyright (c) 2026 Codepositor Contributors
 *
 * This file is part of Codepositor - https://github.com/jloons/codepositor
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_AUDIO_ANALYZER_H
#define LMMS_AUDIO_ANALYZER_H

#include <array>
#include <vector>

#include <QString>
#include <QStringList>

#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms
{

enum class ReferenceRole
{
	Auto,
	Melody,
	Bass,
	Drums,
	Chords
};

struct EqBandsDb
{
	float sub = -96.0f;       // 20 - 60 Hz
	float bass = -96.0f;      // 60 - 250 Hz
	float lowMid = -96.0f;    // 250 - 500 Hz
	float mid = -96.0f;       // 500 - 2000 Hz
	float upperMid = -96.0f;  // 2000 - 4000 Hz
	float presence = -96.0f;  // 4000 - 8000 Hz
	float air = -96.0f;       // 8000 - 20000 Hz
};

struct AudioAnalysisReport
{
	bool ok = false;
	QString error;
	double durationSec = 0.0;
	int sampleRate = 44100;
	bool isSilent = true;
	float peakDb = -96.0f;
	int clippingSamples = 0;
	float rmsDb = -96.0f;
	float lufsApproxDb = -96.0f;
	float crestFactorDb = 0.0f;

	EqBandsDb eqBands;
	std::array<float, 7> bandEnergyRatio{}; // normalized 0..1 linear ratios across the 7 bands
	float spectralCentroidHz = 0.0f;
	float spectralRolloffHz = 0.0f;
	float zeroCrossingRate = 0.0f;
	float harmonicity = 0.0f;  // 0 noisy .. 1 strongly tonal
	float thdRatio = 0.0f;     // upper harmonic distortion indicator

	float stereoWidth = 0.0f;   // 0 mono .. 1 wide stereo
	float lrCorrelation = 1.0f; // -1 out-of-phase .. +1 identical L/R
	float panBalance = 0.0f;    // -1 full left .. +1 full right

	float attackMs = 0.0f;
	float decayMs = 0.0f;
	float tailDecayMs = 0.0f;        // post-onset reverb/tail decay estimate
	float delayPeriodMs = 0.0f;      // strongest envelope periodicity 50..1000ms
	float modulationStrength = 0.0f; // 0..1 envelope autocorrelation peak

	float f0Hz = 0.0f;
	QString detectedNote;
	std::array<float, 13> mfcc{};
	QStringList inferredTags;
};

struct ExtractedNoteEvent
{
	double startSec = 0.0;
	double durationSec = 0.0;
	int midiKey = 60;
	int velocity = 100;
};

struct ExtractedDrumHit
{
	double timeSec = 0.0;
	QString band; // "kick", "snare", "hihat"
	int velocity = 100;
};

struct DetectedChordSegment
{
	double startSec = 0.0;
	double endSec = 0.0;
	QString chord;
	float confidence = 0.0f;
};

struct ReferenceAnalysisReport
{
	bool ok = false;
	QString error;
	AudioAnalysisReport acoustics;
	float estimatedBpm = 120.0f;
	QString detectedKey;
	std::array<float, 12> chromagram{};
	std::vector<double> onsetsSec;
	std::vector<ExtractedNoteEvent> notes;
	std::vector<ExtractedDrumHit> drumHits;
	std::vector<DetectedChordSegment> chords;
};

struct AudioComparisonReport
{
	bool ok = false;
	QString error;
	float similarity = 0.0f; // 0..1
	float loudnessDiffDb = 0.0f;
	EqBandsDb eqDiffDb;
	float stereoWidthDiff = 0.0f;
	float tailDecayDiffMs = 0.0f;
	float crestFactorDiffDb = 0.0f;
	float brightnessDiffHz = 0.0f;
	QStringList hints;
};

class LMMS_EXPORT AudioAnalyzer
{
public:
	//! Analyze an audio buffer directly (with optional [startSec, endSec] time window; endSec <= 0 means full)
	static AudioAnalysisReport analyzeBuffer(const std::vector<SampleFrame>& frames, int sampleRate,
		double startSec = 0.0, double endSec = -1.0);

	//! Decode and analyze an audio file (wav/ogg/flac/mp3) with optional time range
	static AudioAnalysisReport analyzeFile(const QString& audioFile,
		double startSec = 0.0, double endSec = -1.0);

	//! Analyze a reference clip or external Level-B stem for musical events + FX/spectral profile
	static ReferenceAnalysisReport analyzeReference(const QString& audioFile,
		ReferenceRole role = ReferenceRole::Auto,
		double startSec = 0.0, double endSec = -1.0);

	//! Compute an actionable acoustic diff between a rendered clip and a target reference clip
	static AudioComparisonReport compareFiles(const QString& candidateFile, const QString& referenceFile,
		double candStartSec = 0.0, double candEndSec = -1.0,
		double refStartSec = 0.0, double refEndSec = -1.0);

	//! Compute timbre similarity (0..1) between two acoustic profiles (used by match-assets)
	static float timbreSimilarity(const AudioAnalysisReport& a, const AudioAnalysisReport& b);
};

} // namespace lmms

#endif // LMMS_AUDIO_ANALYZER_H
