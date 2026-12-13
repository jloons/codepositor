/*
 * AudioAnalyzer.cpp - Native C++ DSP analyzer for verification, reference stems & FX diffing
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

#include "AudioAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

#include <fftw3.h>

#include "MusicalNotation.h"
#include "SampleDecoder.h"

namespace lmms
{

namespace
{

constexpr float FloorDb = -96.0f;

float linearToDb(double val)
{
	if (val <= 1e-5) { return FloorDb; }
	return static_cast<float>(20.0 * std::log10(val));
}

float hzToMel(float hz)
{
	return 2595.0f * std::log10(1.0f + hz / 700.0f);
}

float melToHz(float mel)
{
	return 700.0f * (std::pow(10.0f, mel / 2595.0f) - 1.0f);
}

int hzToMidi(float hz)
{
	if (hz <= 20.0f) { return -1; }
	return static_cast<int>(std::lround(69.0 + 12.0 * std::log2(hz / 440.0)));
}

//! YIN monophonic fundamental frequency estimator on a mono frame window
float estimateYinPitch(const float* samples, int length, int sampleRate, float minHz, float maxHz,
	float& outClarity)
{
	outClarity = 0.0f;
	const int minTau = std::max(2, static_cast<int>(sampleRate / std::max(50.0f, maxHz)));
	const int maxTau = std::min(length / 2 - 1, static_cast<int>(sampleRate / std::max(20.0f, minHz)));
	if (maxTau <= minTau + 2) { return 0.0f; }

	std::vector<float> diff(static_cast<std::size_t>(maxTau + 1), 0.0f);
	for (int tau = 1; tau <= maxTau; ++tau)
	{
		double sum = 0.0;
		for (int j = 0; j < maxTau; ++j)
		{
			const float d = samples[j] - samples[j + tau];
			sum += static_cast<double>(d) * d;
		}
		diff[tau] = static_cast<float>(sum);
	}

	std::vector<float> cmndf(static_cast<std::size_t>(maxTau + 1), 1.0f);
	double runningSum = 0.0;
	for (int tau = 1; tau <= maxTau; ++tau)
	{
		runningSum += diff[tau];
		cmndf[tau] = runningSum > 1e-12 ? static_cast<float>(diff[tau] * tau / runningSum) : 1.0f;
	}

	constexpr float Threshold = 0.18f;
	int bestTau = -1;
	float minVal = 1.0f;
	for (int tau = minTau; tau <= maxTau; ++tau)
	{
		if (cmndf[tau] < Threshold)
		{
			while (tau + 1 <= maxTau && cmndf[tau + 1] < cmndf[tau]) { ++tau; }
			bestTau = tau;
			minVal = cmndf[tau];
			break;
		}
		if (cmndf[tau] < minVal)
		{
			minVal = cmndf[tau];
			bestTau = tau;
		}
	}

	if (bestTau < minTau || minVal > 0.35f) { return 0.0f; }

	// Parabolic interpolation around bestTau
	float refinedTau = static_cast<float>(bestTau);
	if (bestTau > 1 && bestTau < maxTau)
	{
		const float s0 = cmndf[bestTau - 1];
		const float s1 = cmndf[bestTau];
		const float s2 = cmndf[bestTau + 1];
		const float denom = 2.0f * (2.0f * s1 - s2 - s0);
		if (std::fabs(denom) > 1e-6f)
		{
			refinedTau += (s2 - s0) / denom;
		}
	}

	outClarity = std::clamp(1.0f - minVal, 0.0f, 1.0f);
	return refinedTau > 0.0f ? (static_cast<float>(sampleRate) / refinedTau) : 0.0f;
}

//! Match a 12-bin chromagram to the best chord symbol
std::pair<QString, float> matchChordFromChroma(const std::array<float, 12>& chroma)
{
	struct Template
	{
		const char* suffix;
		std::vector<int> ivs;
	};
	static const std::vector<Template> s_templates = {
		{"", {0, 4, 7}},
		{"m", {0, 3, 7}},
		{"7", {0, 4, 7, 10}},
		{"maj7", {0, 4, 7, 11}},
		{"m7", {0, 3, 7, 10}},
		{"dim", {0, 3, 6}},
		{"sus4", {0, 5, 7}},
		{"sus2", {0, 2, 7}}
	};

	float chromaNorm = 0.0f;
	for (float v : chroma) { chromaNorm += v * v; }
	chromaNorm = std::sqrt(chromaNorm);
	if (chromaNorm < 1e-6f) { return {QStringLiteral("N"), 0.0f}; }

	QString bestName = QStringLiteral("N");
	float bestScore = -1.0f;
	for (int root = 0; root < 12; ++root)
	{
		for (const auto& tmpl : s_templates)
		{
			float dot = 0.0f;
			for (int iv : tmpl.ivs)
			{
				dot += chroma[(root + iv) % 12];
			}
			const float score = dot / (chromaNorm * std::sqrt(static_cast<float>(tmpl.ivs.size())));
			if (score > bestScore)
			{
				bestScore = score;
				bestName = MusicalNotation::formatPitchClass(root) + QString::fromLatin1(tmpl.suffix);
			}
		}
	}
	return {bestName, std::clamp(bestScore, 0.0f, 1.0f)};
}

//! Estimate musical key from global chromagram using Krumhansl-Schmuckler profiles
QString detectKeyFromChroma(const std::array<float, 12>& chroma)
{
	static constexpr std::array<float, 12> s_majorProf = {
		6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f
	};
	static constexpr std::array<float, 12> s_minorProf = {
		6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f
	};

	auto corr = [&](const std::array<float, 12>& prof, int shift) -> float
	{
		double dot = 0.0;
		double na = 0.0;
		double nb = 0.0;
		for (int i = 0; i < 12; ++i)
		{
			const double a = chroma[(i + shift) % 12];
			const double b = prof[i];
			dot += a * b;
			na += a * a;
			nb += b * b;
		}
		return (na > 1e-9 && nb > 1e-9) ? static_cast<float>(dot / std::sqrt(na * nb)) : 0.0f;
	};

	QString bestKey = QStringLiteral("C major");
	float bestScore = -1.0f;
	for (int r = 0; r < 12; ++r)
	{
		const float maj = corr(s_majorProf, r);
		if (maj > bestScore)
		{
			bestScore = maj;
			bestKey = MusicalNotation::formatPitchClass(r) + QStringLiteral(" major");
		}
		const float min = corr(s_minorProf, r);
		if (min > bestScore)
		{
			bestScore = min;
			bestKey = MusicalNotation::formatPitchClass(r) + QStringLiteral(" minor");
		}
	}
	return bestKey;
}

std::vector<SampleFrame> sliceFrames(const std::vector<SampleFrame>& frames, int sampleRate,
	double startSec, double endSec)
{
	if (frames.empty() || sampleRate <= 0) { return {}; }
	const std::size_t startIdx = static_cast<std::size_t>(
		std::clamp<double>(startSec * sampleRate, 0.0, static_cast<double>(frames.size())));
	const std::size_t endIdx = (endSec > startSec)
		? static_cast<std::size_t>(std::clamp<double>(endSec * sampleRate, static_cast<double>(startIdx),
			static_cast<double>(frames.size())))
		: frames.size();
	if (endIdx <= startIdx) { return {}; }
	return std::vector<SampleFrame>(frames.begin() + static_cast<std::ptrdiff_t>(startIdx),
		frames.begin() + static_cast<std::ptrdiff_t>(endIdx));
}

} // namespace

AudioAnalysisReport AudioAnalyzer::analyzeBuffer(const std::vector<SampleFrame>& rawFrames, int sampleRate,
	double startSec, double endSec)
{
	AudioAnalysisReport rep;
	rep.sampleRate = sampleRate > 0 ? sampleRate : 44100;

	const std::vector<SampleFrame> frames = sliceFrames(rawFrames, rep.sampleRate, startSec, endSec);
	if (frames.empty())
	{
		rep.error = QStringLiteral("Audio slice is empty");
		return rep;
	}

	const std::size_t n = frames.size();
	rep.durationSec = static_cast<double>(n) / static_cast<double>(rep.sampleRate);

	std::vector<float> mono(n, 0.0f);
	double sumSqL = 0.0;
	double sumSqR = 0.0;
	double sumLR = 0.0;
	double sumMidSq = 0.0;
	double sumSideSq = 0.0;
	float peak = 0.0f;
	int clipCount = 0;
	int zeroCrossings = 0;

	for (std::size_t i = 0; i < n; ++i)
	{
		const float l = frames[i].left();
		const float r = frames[i].right();
		const float m = 0.5f * (l + r);
		const float s = 0.5f * (l - r);
		mono[i] = m;

		const float absMax = std::max(std::fabs(l), std::fabs(r));
		peak = std::max(peak, absMax);
		if (absMax >= 0.999f) { ++clipCount; }

		sumSqL += static_cast<double>(l) * l;
		sumSqR += static_cast<double>(r) * r;
		sumLR += static_cast<double>(l) * r;
		sumMidSq += static_cast<double>(m) * m;
		sumSideSq += static_cast<double>(s) * s;

		if (i > 0 && ((mono[i - 1] >= 0.0f && mono[i] < 0.0f) || (mono[i - 1] < 0.0f && mono[i] >= 0.0f)))
		{
			++zeroCrossings;
		}
	}

	const double rms = std::sqrt((sumSqL + sumSqR) / (2.0 * static_cast<double>(n)));
	rep.peakDb = linearToDb(peak);
	rep.rmsDb = linearToDb(rms);
	rep.lufsApproxDb = rep.rmsDb - 0.691f;
	rep.clippingSamples = clipCount;
	rep.isSilent = (peak < 1e-4f);
	rep.crestFactorDb = rep.isSilent ? 0.0f : std::max(0.0f, rep.peakDb - rep.rmsDb);
	rep.zeroCrossingRate = static_cast<float>(zeroCrossings) / static_cast<float>(n);

	// Stereo width, correlation & pan balance
	const double denomCorr = std::sqrt(sumSqL * sumSqR);
	rep.lrCorrelation = denomCorr > 1e-12 ? static_cast<float>(std::clamp(sumLR / denomCorr, -1.0, 1.0)) : 1.0f;
	const double totalMS = sumMidSq + sumSideSq;
	rep.stereoWidth = totalMS > 1e-12 ? static_cast<float>(std::clamp(sumSideSq / totalMS, 0.0, 1.0)) : 0.0f;
	const double denomPan = std::sqrt(sumSqL) + std::sqrt(sumSqR);
	rep.panBalance = denomPan > 1e-12
		? static_cast<float>(std::clamp((std::sqrt(sumSqR) - std::sqrt(sumSqL)) / denomPan, -1.0, 1.0))
		: 0.0f;

	if (rep.isSilent)
	{
		rep.ok = true;
		rep.inferredTags.append(QStringLiteral("silent"));
		return rep;
	}

	// Envelope analysis in 5ms hops (attack, decay, tail decay, modulation periodicity)
	const int envHop = std::max(1, rep.sampleRate / 200);
	std::vector<float> env;
	env.reserve(n / envHop + 1);
	for (std::size_t i = 0; i < n; i += envHop)
	{
		const std::size_t end = std::min(n, i + static_cast<std::size_t>(envHop));
		double sq = 0.0;
		for (std::size_t j = i; j < end; ++j) { sq += static_cast<double>(mono[j]) * mono[j]; }
		env.push_back(static_cast<float>(std::sqrt(sq / static_cast<double>(end - i))));
	}

	if (!env.empty())
	{
		const auto maxIt = std::max_element(env.begin(), env.end());
		const float envPeak = *maxIt;
		const std::size_t peakIdx = static_cast<std::size_t>(std::distance(env.begin(), maxIt));

		// Attack: first frame > 10% peak to peak
		std::size_t startEnv = 0;
		for (std::size_t i = 0; i <= peakIdx; ++i)
		{
			if (env[i] >= envPeak * 0.1f) { startEnv = i; break; }
		}
		rep.attackMs = static_cast<float>(peakIdx - startEnv) * (1000.0f / 200.0f);

		// Decay: peak to 10% (-20 dB) after peak
		std::size_t endEnv = env.size() - 1;
		for (std::size_t i = peakIdx; i < env.size(); ++i)
		{
			if (env[i] <= envPeak * 0.1f) { endEnv = i; break; }
		}
		rep.decayMs = static_cast<float>(endEnv - peakIdx) * (1000.0f / 200.0f);

		// Tail decay (time from peak down to -30 dB, capturing reverb/delay tails)
		std::size_t tailEnd = env.size() - 1;
		for (std::size_t i = peakIdx; i < env.size(); ++i)
		{
			if (env[i] <= envPeak * 0.0316f) { tailEnd = i; break; }
		}
		rep.tailDecayMs = static_cast<float>(tailEnd - peakIdx) * (1000.0f / 200.0f);

		// Envelope autocorrelation for delay / tremolo periodicity (50ms .. 1000ms => lags 10..200)
		if (env.size() > 30)
		{
			const float meanEnv = std::accumulate(env.begin(), env.end(), 0.0f) / static_cast<float>(env.size());
			double var = 0.0;
			for (float e : env) { var += (e - meanEnv) * (e - meanEnv); }
			if (var > 1e-9)
			{
				const std::size_t maxLag = std::min<std::size_t>(200, env.size() / 2);
				float bestR = 0.0f;
				std::size_t bestLag = 0;
				for (std::size_t lag = 10; lag < maxLag; ++lag)
				{
					double cov = 0.0;
					for (std::size_t i = 0; i + lag < env.size(); ++i)
					{
						cov += (env[i] - meanEnv) * (env[i + lag] - meanEnv);
					}
					const float r = static_cast<float>(cov / var);
					if (r > bestR)
					{
						bestR = r;
						bestLag = lag;
					}
				}
				rep.modulationStrength = std::clamp(bestR, 0.0f, 1.0f);
				rep.delayPeriodMs = bestR > 0.25f ? static_cast<float>(bestLag) * 5.0f : 0.0f;
			}
		}
	}

	// STFT Spectral analysis over active frames (2048-point FFT, 50% overlap)
	constexpr int FftSize = 2048;
	constexpr int HopSize = 1024;
	constexpr int NumBins = FftSize / 2 + 1;

	std::vector<float> window(FftSize);
	for (int i = 0; i < FftSize; ++i)
	{
		window[i] = 0.5f * (1.0f - std::cos(2.0f * std::numbers::pi_v<float> * i / (FftSize - 1)));
	}

	float* fftIn = fftwf_alloc_real(FftSize);
	fftwf_complex* fftOut = fftwf_alloc_complex(NumBins);
	fftwf_plan plan = fftwf_plan_dft_r2c_1d(FftSize, fftIn, fftOut, FFTW_ESTIMATE);

	std::vector<double> avgPower(NumBins, 0.0);
	int activeWindows = 0;
	const float activeThresh = static_cast<float>(rms * 0.15);

	const std::size_t numSteps = n >= FftSize ? ((n - FftSize) / HopSize + 1) : 1;
	for (std::size_t step = 0; step < numSteps; ++step)
	{
		const std::size_t offset = step * HopSize;
		double frameSq = 0.0;
		for (int i = 0; i < FftSize; ++i)
		{
			const float sample = (offset + i < n) ? mono[offset + i] : 0.0f;
			fftIn[i] = sample * window[i];
			frameSq += static_cast<double>(sample) * sample;
		}
		if (numSteps > 1 && std::sqrt(frameSq / FftSize) < activeThresh)
		{
			continue; // skip silent regions so long clips still fingerprint their active timbre
		}

		fftwf_execute(plan);
		for (int b = 0; b < NumBins; ++b)
		{
			const double re = fftOut[b][0];
			const double im = fftOut[b][1];
			avgPower[b] += (re * re + im * im) / static_cast<double>(FftSize * FftSize);
		}
		++activeWindows;
	}

	fftwf_destroy_plan(plan);
	fftwf_free(fftIn);
	fftwf_free(fftOut);

	if (activeWindows == 0) { activeWindows = 1; }
	for (double& p : avgPower) { p /= static_cast<double>(activeWindows); }

	// 7-band EQ energies, centroid & rolloff
	static constexpr std::array<float, 8> s_bandEdges = {
		20.0f, 60.0f, 250.0f, 500.0f, 2000.0f, 4000.0f, 8000.0f, 20000.0f
	};
	std::array<double, 7> bandPower{};
	double weightedFreq = 0.0;
	double totalPow = 0.0;

	const float binHz = static_cast<float>(rep.sampleRate) / static_cast<float>(FftSize);
	for (int b = 1; b < NumBins; ++b)
	{
		const float freq = b * binHz;
		const double p = avgPower[b];
		weightedFreq += p * freq;
		totalPow += p;

		for (int band = 0; band < 7; ++band)
		{
			if (freq >= s_bandEdges[band] && freq < s_bandEdges[band + 1])
			{
				bandPower[band] += p;
				break;
			}
		}
	}

	rep.spectralCentroidHz = totalPow > 1e-12 ? static_cast<float>(weightedFreq / totalPow) : 0.0f;

	double accumPow = 0.0;
	for (int b = 1; b < NumBins; ++b)
	{
		accumPow += avgPower[b];
		if (accumPow >= totalPow * 0.85)
		{
			rep.spectralRolloffHz = b * binHz;
			break;
		}
	}

	std::array<float, 7> bandDb{};
	for (int i = 0; i < 7; ++i)
	{
		bandDb[i] = linearToDb(std::sqrt(bandPower[i]));
		rep.bandEnergyRatio[i] = totalPow > 1e-12 ? static_cast<float>(bandPower[i] / totalPow) : 0.0f;
	}
	rep.eqBands = EqBandsDb{bandDb[0], bandDb[1], bandDb[2], bandDb[3], bandDb[4], bandDb[5], bandDb[6]};

	// 13-coefficient Mel-band DCT (compact MFCC timbre fingerprint)
	constexpr int NumMels = 20;
	const float melLow = hzToMel(40.0f);
	const float melHigh = hzToMel(std::min(16000.0f, rep.sampleRate * 0.48f));
	std::array<float, NumMels> melLogEnergy{};
	for (int m = 0; m < NumMels; ++m)
	{
		const float fLeft = melToHz(melLow + (melHigh - melLow) * m / (NumMels + 1));
		const float fCenter = melToHz(melLow + (melHigh - melLow) * (m + 1) / (NumMels + 1));
		const float fRight = melToHz(melLow + (melHigh - melLow) * (m + 2) / (NumMels + 1));
		double e = 0.0;
		for (int b = 1; b < NumBins; ++b)
		{
			const float freq = b * binHz;
			if (freq >= fLeft && freq <= fCenter && fCenter > fLeft)
			{
				e += avgPower[b] * ((freq - fLeft) / (fCenter - fLeft));
			}
			else if (freq > fCenter && freq <= fRight && fRight > fCenter)
			{
				e += avgPower[b] * ((fRight - freq) / (fRight - fCenter));
			}
		}
		melLogEnergy[m] = std::log(std::max(1e-12, e));
	}
	for (int k = 0; k < 13; ++k)
	{
		double sum = 0.0;
		for (int m = 0; m < NumMels; ++m)
		{
			sum += melLogEnergy[m] * std::cos(std::numbers::pi * k * (m + 0.5) / NumMels);
		}
		rep.mfcc[k] = static_cast<float>(sum);
	}

	// Fundamental pitch (YIN on highest-energy 2048-sample segment)
	if (n >= 1024)
	{
		const int winLen = static_cast<int>(std::min<std::size_t>(4096, n));
		std::size_t bestStart = 0;
		double bestE = -1.0;
		const std::size_t stride = std::max<std::size_t>(512, n / 16);
		for (std::size_t off = 0; off + winLen <= n; off += stride)
		{
			double e = 0.0;
			for (int i = 0; i < winLen; ++i) { e += mono[off + i] * mono[off + i]; }
			if (e > bestE) { bestE = e; bestStart = off; }
		}
		float clarity = 0.0f;
		rep.f0Hz = estimateYinPitch(mono.data() + bestStart, winLen, rep.sampleRate, 35.0f, 2000.0f, clarity);
		rep.harmonicity = clarity;
		if (rep.f0Hz > 20.0f)
		{
			const int midi = hzToMidi(rep.f0Hz);
			if (midi >= 0 && midi <= 127) { rep.detectedNote = MusicalNotation::formatNote(midi); }

			// Estimate THD / upper harmonic presence relative to fundamental
			const int f0Bin = std::clamp(static_cast<int>(std::lround(rep.f0Hz / binHz)), 1, NumBins - 1);
			const double f0Pow = avgPower[f0Bin] + 1e-12;
			double harmPow = 0.0;
			for (int h = 2; h <= 6; ++h)
			{
				const int hb = f0Bin * h;
				if (hb < NumBins) { harmPow += avgPower[hb]; }
			}
			rep.thdRatio = static_cast<float>(std::clamp(std::sqrt(harmPow / f0Pow), 0.0, 4.0));
		}
	}

	// Infer compact acoustic tags for AI search-assets (calibrated for power-spectrum centroid)
	if (rep.bandEnergyRatio[0] + rep.bandEnergyRatio[1] > 0.55f) { rep.inferredTags.append(QStringLiteral("sub-heavy")); }
	if (rep.spectralCentroidHz < 450.0f) { rep.inferredTags.append(QStringLiteral("dark")); }
	else if (rep.spectralCentroidHz < 1600.0f) { rep.inferredTags.append(QStringLiteral("warm")); }
	else { rep.inferredTags.append(QStringLiteral("bright")); }

	if (rep.attackMs <= 15.0f && rep.crestFactorDb >= 10.0f) { rep.inferredTags.append(QStringLiteral("punchy")); }
	if (rep.decayMs <= 300.0f && rep.durationSec <= 2.5) { rep.inferredTags.append(QStringLiteral("one-shot")); }
	else if (rep.attackMs >= 80.0f) { rep.inferredTags.append(QStringLiteral("pad")); }
	if (rep.harmonicity >= 0.7f) { rep.inferredTags.append(QStringLiteral("tonal")); }
	else if (rep.harmonicity <= 0.35f) { rep.inferredTags.append(QStringLiteral("noisy")); }
	if (rep.stereoWidth >= 0.25f) { rep.inferredTags.append(QStringLiteral("wide-stereo")); }
	if (rep.tailDecayMs >= 500.0f) { rep.inferredTags.append(QStringLiteral("reverberant")); }

	rep.ok = true;
	return rep;
}

AudioAnalysisReport AudioAnalyzer::analyzeFile(const QString& audioFile, double startSec, double endSec)
{
	AudioAnalysisReport rep;
	const auto decoded = SampleDecoder::decode(audioFile);
	if (!decoded.has_value())
	{
		rep.error = QStringLiteral("Failed to decode audio file: ") + audioFile;
		return rep;
	}
	return analyzeBuffer(decoded->data, decoded->sampleRate, startSec, endSec);
}

ReferenceAnalysisReport AudioAnalyzer::analyzeReference(const QString& audioFile, ReferenceRole role,
	double startSec, double endSec)
{
	ReferenceAnalysisReport out;
	const auto decoded = SampleDecoder::decode(audioFile);
	if (!decoded.has_value())
	{
		out.error = QStringLiteral("Failed to decode reference audio file: ") + audioFile;
		return out;
	}

	const int sr = decoded->sampleRate > 0 ? decoded->sampleRate : 44100;
	const std::vector<SampleFrame> frames = sliceFrames(decoded->data, sr, startSec, endSec);
	if (frames.empty())
	{
		out.error = QStringLiteral("Reference audio slice is empty");
		return out;
	}

	out.acoustics = analyzeBuffer(frames, sr, 0.0, -1.0);
	if (!out.acoustics.ok)
	{
		out.error = out.acoustics.error;
		return out;
	}

	const std::size_t n = frames.size();
	std::vector<float> mono(n, 0.0f);
	for (std::size_t i = 0; i < n; ++i) { mono[i] = 0.5f * (frames[i].left() + frames[i].right()); }

	// STFT pass for spectral flux onsets, 3-band drum flux, and time-varying chromagram
	constexpr int FftSize = 2048;
	constexpr int HopSize = 512;
	constexpr int NumBins = FftSize / 2 + 1;
	const float binHz = static_cast<float>(sr) / static_cast<float>(FftSize);
	const double hopSec = static_cast<double>(HopSize) / static_cast<double>(sr);

	std::vector<float> window(FftSize);
	for (int i = 0; i < FftSize; ++i)
	{
		window[i] = 0.5f * (1.0f - std::cos(2.0f * std::numbers::pi_v<float> * i / (FftSize - 1)));
	}

	float* fftIn = fftwf_alloc_real(FftSize);
	fftwf_complex* fftOut = fftwf_alloc_complex(NumBins);
	fftwf_plan plan = fftwf_plan_dft_r2c_1d(FftSize, fftIn, fftOut, FFTW_ESTIMATE);

	const std::size_t numFrames = n >= FftSize ? ((n - FftSize) / HopSize + 1) : 1;
	std::vector<float> prevMag(NumBins, 0.0f);
	std::vector<float> flux(numFrames, 0.0f);
	std::vector<float> fluxLow(numFrames, 0.0f);
	std::vector<float> fluxMid(numFrames, 0.0f);
	std::vector<float> fluxHigh(numFrames, 0.0f);
	std::vector<std::array<float, 12>> frameChroma(numFrames);

	for (std::size_t f = 0; f < numFrames; ++f)
	{
		const std::size_t off = f * HopSize;
		for (int i = 0; i < FftSize; ++i)
		{
			fftIn[i] = (off + i < n ? mono[off + i] : 0.0f) * window[i];
		}
		fftwf_execute(plan);

		float fl = 0.0f;
		float fLow = 0.0f;
		float fMid = 0.0f;
		float fHigh = 0.0f;
		std::array<float, 12> ch{};

		for (int b = 1; b < NumBins; ++b)
		{
			const float mag = std::sqrt(fftOut[b][0] * fftOut[b][0] + fftOut[b][1] * fftOut[b][1]);
			const float diff = std::max(0.0f, mag - prevMag[b]);
			prevMag[b] = mag;

			const float hz = b * binHz;
			fl += diff;
			if (hz >= 25.0f && hz < 160.0f) { fLow += diff; }
			else if (hz >= 160.0f && hz < 2500.0f) { fMid += diff; }
			else if (hz >= 3500.0f && hz < 18000.0f) { fHigh += diff; }

			if (hz >= 55.0f && hz <= 4200.0f)
			{
				const int midi = hzToMidi(hz);
				if (midi >= 0)
				{
					ch[midi % 12] += mag;
					out.chromagram[midi % 12] += mag;
				}
			}
		}

		flux[f] = fl;
		fluxLow[f] = fLow;
		fluxMid[f] = fMid;
		fluxHigh[f] = fHigh;
		frameChroma[f] = ch;
	}

	fftwf_destroy_plan(plan);
	fftwf_free(fftIn);
	fftwf_free(fftOut);

	// Normalize global chromagram & detect key (omit for drums or short non-tonal one-shots)
	const float maxCh = *std::max_element(out.chromagram.begin(), out.chromagram.end());
	if (maxCh > 1e-6f)
	{
		for (float& v : out.chromagram) { v /= maxCh; }
	}
	const bool shortNonTonal = (out.acoustics.durationSec < 1.5 && out.acoustics.harmonicity < 0.35f);
	if (role == ReferenceRole::Drums || shortNonTonal)
	{
		out.detectedKey.clear();
	}
	else
	{
		out.detectedKey = detectKeyFromChroma(out.chromagram);
	}

	// Peak-pick onsets from spectral flux
	auto pickOnsets = [&](const std::vector<float>& curve, float mult, double minGapSec) -> std::vector<std::pair<double, float>>
	{
		std::vector<std::pair<double, float>> hits;
		if (curve.size() < 5) { return hits; }
		const float mean = std::accumulate(curve.begin(), curve.end(), 0.0f) / static_cast<float>(curve.size());
		const float maxV = *std::max_element(curve.begin(), curve.end());
		const float thresh = std::max(mean * mult, maxV * 0.12f);

		double lastT = -1.0;
		for (std::size_t i = 2; i + 2 < curve.size(); ++i)
		{
			if (curve[i] > thresh && curve[i] >= curve[i - 1] && curve[i] > curve[i + 1])
			{
				const double tSec = i * hopSec;
				if (lastT < 0.0 || (tSec - lastT) >= minGapSec)
				{
					hits.push_back({tSec, maxV > 1e-6f ? (curve[i] / maxV) : 0.8f});
					lastT = tSec;
				}
			}
		}
		return hits;
	};

	const auto globalOnsets = pickOnsets(flux, 1.8f, 0.06);
	for (const auto& [tSec, _] : globalOnsets) { out.onsetsSec.push_back(tSec); }

	// Estimate BPM via flux autocorrelation (60..190 BPM); omit for short one-shots (< 2.0s)
	out.estimatedBpm = 0.0f;
	if (out.acoustics.durationSec >= 2.0 && flux.size() > 32)
	{
		const int minLag = std::max(1, static_cast<int>(std::lround((60.0 / 190.0) / hopSec)));
		const int maxLag = std::min<int>(static_cast<int>(flux.size() / 2),
			static_cast<int>(std::lround((60.0 / 60.0) / hopSec)));
		double bestCorr = -1.0;
		int bestLag = minLag;
		for (int lag = minLag; lag <= maxLag; ++lag)
		{
			double c = 0.0;
			for (std::size_t i = 0; i + lag < flux.size(); ++i) { c += flux[i] * flux[i + lag]; }
			if (c > bestCorr)
			{
				bestCorr = c;
				bestLag = lag;
			}
		}
		if (bestLag > 0 && bestCorr > 0.0)
		{
			out.estimatedBpm = static_cast<float>(std::round(60.0 / (bestLag * hopSec)));
		}
	}

	// Determine effective role
	ReferenceRole effRole = role;
	if (effRole == ReferenceRole::Auto)
	{
		if (out.acoustics.harmonicity < 0.35f) { effRole = ReferenceRole::Drums; }
		else if (out.acoustics.f0Hz > 30.0f && out.acoustics.f0Hz < 160.0f) { effRole = ReferenceRole::Bass; }
		else { effRole = ReferenceRole::Melody; }
	}

	// Role-specific extraction
	if (effRole == ReferenceRole::Melody || effRole == ReferenceRole::Bass)
	{
		const float minHz = (effRole == ReferenceRole::Bass) ? 35.0f : 75.0f;
		const float maxHz = (effRole == ReferenceRole::Bass) ? 400.0f : 1800.0f;
		std::vector<double> boundaries = out.onsetsSec;
		if (boundaries.empty()) { boundaries.push_back(0.0); }
		boundaries.push_back(out.acoustics.durationSec);

		for (std::size_t i = 0; i + 1 < boundaries.size(); ++i)
		{
			const double segStart = boundaries[i];
			const double segEnd = boundaries[i + 1];
			if (segEnd - segStart < 0.04) { continue; }

			const std::size_t s0 = static_cast<std::size_t>(segStart * sr);
			const std::size_t s1 = std::min(n, static_cast<std::size_t>(segEnd * sr));
			const int win = static_cast<int>(std::min<std::size_t>(4096, s1 - s0));
			if (win < 512) { continue; }

			double segSq = 0.0;
			for (int k = 0; k < win; ++k) { segSq += mono[s0 + k] * mono[s0 + k]; }
			const float segRms = static_cast<float>(std::sqrt(segSq / win));
			if (segRms < 0.01f) { continue; }

			float clarity = 0.0f;
			const float hz = estimateYinPitch(mono.data() + s0, win, sr, minHz, maxHz, clarity);
			const int midi = hzToMidi(hz);
			if (midi >= 20 && midi <= 108 && clarity >= 0.45f)
			{
				ExtractedNoteEvent ev;
				ev.startSec = segStart;
				ev.durationSec = segEnd - segStart;
				ev.midiKey = midi;
				ev.velocity = std::clamp(static_cast<int>(std::lround(segRms * 220.0f)), 25, 130);
				out.notes.push_back(ev);
			}
		}
	}

	if (effRole == ReferenceRole::Drums)
	{
		for (const auto& [tSec, norm] : pickOnsets(fluxLow, 1.9f, 0.07))
		{
			out.drumHits.push_back({tSec, QStringLiteral("kick"), std::clamp(static_cast<int>(norm * 120), 40, 127)});
		}
		for (const auto& [tSec, norm] : pickOnsets(fluxMid, 2.0f, 0.07))
		{
			out.drumHits.push_back({tSec, QStringLiteral("snare"), std::clamp(static_cast<int>(norm * 120), 40, 127)});
		}
		for (const auto& [tSec, norm] : pickOnsets(fluxHigh, 1.8f, 0.05))
		{
			out.drumHits.push_back({tSec, QStringLiteral("hihat"), std::clamp(static_cast<int>(norm * 110), 35, 120)});
		}
		std::sort(out.drumHits.begin(), out.drumHits.end(),
			[](const ExtractedDrumHit& a, const ExtractedDrumHit& b) { return a.timeSec < b.timeSec; });
	}

	if (effRole == ReferenceRole::Chords || role == ReferenceRole::Auto)
	{
		const double barSec = (out.estimatedBpm > 30.0f) ? (240.0 / out.estimatedBpm) : 2.0;
		const std::size_t framesPerWin = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(barSec / hopSec)));
		for (std::size_t startF = 0; startF < frameChroma.size(); startF += framesPerWin)
		{
			const std::size_t endF = std::min(frameChroma.size(), startF + framesPerWin);
			std::array<float, 12> winChroma{};
			for (std::size_t f = startF; f < endF; ++f)
			{
				for (int p = 0; p < 12; ++p) { winChroma[p] += frameChroma[f][p]; }
			}
			const auto [chordName, conf] = matchChordFromChroma(winChroma);
			if (chordName != QStringLiteral("N") && conf > 0.35f)
			{
				out.chords.push_back({startF * hopSec, endF * hopSec, chordName, conf});
			}
		}
	}

	out.ok = true;
	return out;
}

float AudioAnalyzer::timbreSimilarity(const AudioAnalysisReport& a, const AudioAnalysisReport& b)
{
	if (!a.ok || !b.ok || a.isSilent || b.isSilent) { return 0.0f; }

	// Weighted distance across 7 normalized band ratios, MFCCs (c1..c12), harmonicity, and log-centroid
	double bandSq = 0.0;
	for (int i = 0; i < 7; ++i)
	{
		const double d = static_cast<double>(a.bandEnergyRatio[i] - b.bandEnergyRatio[i]);
		bandSq += d * d;
	}
	const double bandDist = std::sqrt(bandSq);

	double mfccDot = 0.0;
	double mfccNa = 0.0;
	double mfccNb = 0.0;
	for (int i = 1; i < 13; ++i)
	{
		mfccDot += static_cast<double>(a.mfcc[i]) * b.mfcc[i];
		mfccNa += static_cast<double>(a.mfcc[i]) * a.mfcc[i];
		mfccNb += static_cast<double>(b.mfcc[i]) * b.mfcc[i];
	}
	const double mfccCos = (mfccNa > 1e-9 && mfccNb > 1e-9) ? (mfccDot / std::sqrt(mfccNa * mfccNb)) : 0.0;
	const double mfccDist = std::clamp(0.5 * (1.0 - mfccCos), 0.0, 1.0);

	const double harmDist = std::fabs(static_cast<double>(a.harmonicity - b.harmonicity));
	const double centA = std::log2(std::max(50.0, static_cast<double>(a.spectralCentroidHz)));
	const double centB = std::log2(std::max(50.0, static_cast<double>(b.spectralCentroidHz)));
	const double centDist = std::fabs(centA - centB) / 4.0;

	const double totalDist = 1.6 * bandDist + 1.2 * mfccDist + 0.6 * harmDist + 0.7 * centDist;
	return static_cast<float>(std::clamp(std::exp(-totalDist), 0.0, 1.0));
}

AudioComparisonReport AudioAnalyzer::compareFiles(const QString& candidateFile, const QString& referenceFile,
	double candStartSec, double candEndSec, double refStartSec, double refEndSec)
{
	AudioComparisonReport cmp;
	const AudioAnalysisReport a = analyzeFile(candidateFile, candStartSec, candEndSec);
	if (!a.ok)
	{
		cmp.error = QStringLiteral("Candidate analysis failed: ") + a.error;
		return cmp;
	}
	const AudioAnalysisReport b = analyzeFile(referenceFile, refStartSec, refEndSec);
	if (!b.ok)
	{
		cmp.error = QStringLiteral("Reference analysis failed: ") + b.error;
		return cmp;
	}

	// All delta fields consistently use (candidate - reference)
	cmp.loudnessDiffDb = a.rmsDb - b.rmsDb;
	cmp.eqDiffDb.sub = a.eqBands.sub - b.eqBands.sub;
	cmp.eqDiffDb.bass = a.eqBands.bass - b.eqBands.bass;
	cmp.eqDiffDb.lowMid = a.eqBands.lowMid - b.eqBands.lowMid;
	cmp.eqDiffDb.mid = a.eqBands.mid - b.eqBands.mid;
	cmp.eqDiffDb.upperMid = a.eqBands.upperMid - b.eqBands.upperMid;
	cmp.eqDiffDb.presence = a.eqBands.presence - b.eqBands.presence;
	cmp.eqDiffDb.air = a.eqBands.air - b.eqBands.air;

	cmp.stereoWidthDiff = a.stereoWidth - b.stereoWidth;
	cmp.tailDecayDiffMs = a.tailDecayMs - b.tailDecayMs; // positive = candidate has longer tail
	cmp.crestFactorDiffDb = a.crestFactorDb - b.crestFactorDb;
	cmp.brightnessDiffHz = a.spectralCentroidHz - b.spectralCentroidHz;

	// Combined perceptual similarity incorporating timbre, EQ balance, stereo width, reverb tail, and dynamics
	const double eqMae = (std::fabs(cmp.eqDiffDb.sub) + std::fabs(cmp.eqDiffDb.bass)
		+ std::fabs(cmp.eqDiffDb.lowMid) + std::fabs(cmp.eqDiffDb.mid) + std::fabs(cmp.eqDiffDb.upperMid)
		+ std::fabs(cmp.eqDiffDb.presence) + std::fabs(cmp.eqDiffDb.air)) / 7.0;
	const double timbreSim = static_cast<double>(timbreSimilarity(a, b));
	const double stereoPen = std::fabs(static_cast<double>(cmp.stereoWidthDiff)) * 1.25;
	const double tailPen = std::min(std::fabs(static_cast<double>(cmp.tailDecayDiffMs)) / 1200.0, 1.5) * 0.55;
	const double dynPen = std::min(std::fabs(static_cast<double>(cmp.crestFactorDiffDb)) / 15.0, 1.0) * 0.35;
	const double eqPen = std::min(eqMae / 14.0, 2.0) * 0.65;
	const double timbrePen = (1.0 - timbreSim) * 0.85;
	cmp.similarity = (a.isSilent && b.isSilent)
		? 1.0f
		: ((a.isSilent != b.isSilent)
			? 0.0f
			: static_cast<float>(std::clamp(std::exp(-(timbrePen + eqPen + stereoPen + tailPen + dynPen)), 0.0, 1.0)));

	// Actionable sound-design hints for the AI agent
	if (cmp.eqDiffDb.sub < -3.0f) { cmp.hints.append(QStringLiteral("Boost sub-bass (20-60 Hz) or lower oscillator octave")); }
	if (cmp.eqDiffDb.bass > 3.5f) { cmp.hints.append(QStringLiteral("Cut muddy bass (60-250 Hz) with EQ or high-pass filter")); }
	if (cmp.eqDiffDb.lowMid > 3.5f) { cmp.hints.append(QStringLiteral("Cut low-mids (250-500 Hz) to reduce boxiness")); }
	if (cmp.eqDiffDb.presence < -3.5f || cmp.eqDiffDb.air < -4.0f)
	{
		cmp.hints.append(QStringLiteral("Increase high frequencies (open low-pass cutoff, boost presence/air EQ, or add subtle saturation)"));
	}
	if (cmp.eqDiffDb.presence > 4.0f || cmp.eqDiffDb.air > 4.5f)
	{
		cmp.hints.append(QStringLiteral("Tame high frequencies (lower low-pass cutoff or shelve down 4-16 kHz)"));
	}
	if (cmp.stereoWidthDiff < -0.15f)
	{
		cmp.hints.append(QStringLiteral("Reference is wider in stereo (consider chorus, stereo enhancer, unison detune, or stereo reverb)"));
	}
	else if (cmp.stereoWidthDiff > 0.2f)
	{
		cmp.hints.append(QStringLiteral("Reference is more mono/centered (narrow stereo width or reduce stereo FX)"));
	}
	if (cmp.tailDecayDiffMs < -180.0f)
	{
		cmp.hints.append(QStringLiteral("Reference has a longer decay tail (add reverb/delay or increase envelope release)"));
	}
	else if (cmp.tailDecayDiffMs > 200.0f)
	{
		cmp.hints.append(QStringLiteral("Reference is drier/tighter (reduce reverb wet/decay or shorten envelope release)"));
	}
	if (cmp.crestFactorDiffDb > 3.0f)
	{
		cmp.hints.append(QStringLiteral("Reference is more compressed/saturated (add compressor or waveshaper/distortion)"));
	}
	if (std::fabs(cmp.loudnessDiffDb) > 2.5f)
	{
		cmp.hints.append(QStringLiteral("Adjust track gain by %1 dB to match reference loudness")
			.arg(QString::number(-cmp.loudnessDiffDb, 'f', 1)));
	}

	cmp.ok = true;
	return cmp;
}

} // namespace lmms
