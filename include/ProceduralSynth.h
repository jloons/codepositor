/*
 * ProceduralSynth.h - Math/floatbeat/bytebeat expression renderer to WAV samples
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

#ifndef LMMS_PROCEDURAL_SYNTH_H
#define LMMS_PROCEDURAL_SYNTH_H

#include <QString>

#include "lmms_export.h"

namespace lmms
{

struct ProceduralSynthOptions
{
	QString expression;
	QString rightExpression; // optional stereo right channel expression
	double durationSec = 1.0;
	int sampleRate = 44100;
	double baseFreqHz = 220.0;
	bool normalize = true;
	bool bytebeatMode = false; // if true, wraps integer output 0..255 -> -1..+1
	unsigned int seed = 1337;
	double lowpassHz = 0.0;   // optional post-process 2-pole low-pass cutoff (> 0 enables)
	double highpassHz = 0.0;  // optional post-process 2-pole high-pass cutoff (> 0 enables)
	double fadeInSec = 0.0;   // optional linear/cosine fade-in duration
	double fadeOutSec = 0.0;  // optional linear/cosine fade-out duration
	double fadeLoopSec = 0.0; // optional seamless crossfade loop overlap duration
};

struct ProceduralSynthResult
{
	bool ok = false;
	QString outputFile;
	int framesRendered = 0;
	int sampleRate = 44100;
	float peakAmplitude = 0.0f;
	QString error;
};

class LMMS_EXPORT ProceduralSynth
{
public:
	//! Render a mathematical / floatbeat / bytebeat expression directly to a WAV file
	static ProceduralSynthResult renderToWav(const ProceduralSynthOptions& options, const QString& outputPath);
};

} // namespace lmms

#endif // LMMS_PROCEDURAL_SYNTH_H
