/*
 * AudioAnalyzerTest.cpp - Unit tests for ProceduralSynth, AudioAnalyzer & AssetIndex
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

#include "AssetIndex.h"
#include "AudioAnalyzer.h"
#include "ProceduralSynth.h"
#include "ProjectYamlFormat.h"

#include <QDir>
#include <QTemporaryDir>
#include <QtTest>

class AudioAnalyzerTest : public QObject
{
	Q_OBJECT
private slots:
	void proceduralSynthAndPitchAnalysis()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString wavPath = tmp.filePath("sine_a4.wav");

		ProceduralSynthOptions opts;
		opts.expression = QStringLiteral("sin(tau*440*t)*0.5");
		opts.durationSec = 0.5;
		opts.sampleRate = 44100;
		opts.normalize = false;

		const ProceduralSynthResult sres = ProceduralSynth::renderToWav(opts, wavPath);
		QVERIFY2(sres.ok, qPrintable(sres.error));
		QCOMPARE(sres.framesRendered, 22050);

		const AudioAnalysisReport rep = AudioAnalyzer::analyzeFile(wavPath);
		QVERIFY2(rep.ok, qPrintable(rep.error));
		QVERIFY(!rep.isSilent);
		QCOMPARE(rep.clippingSamples, 0);
		QVERIFY(rep.f0Hz > 430.0f && rep.f0Hz < 450.0f);
		QCOMPARE(rep.detectedNote, QStringLiteral("A4"));
		QVERIFY(rep.harmonicity > 0.8f);
		QVERIFY(rep.stereoWidth < 0.05f);
	}

	void stereoWidthAndCompareDiff()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString darkMono = tmp.filePath("dark_mono.wav");
		const QString brightWide = tmp.filePath("bright_wide.wav");

		ProceduralSynthOptions optA;
		optA.expression = QStringLiteral("sin(tau*110*t)*0.6");
		optA.durationSec = 0.5;
		optA.normalize = false;
		QVERIFY(ProceduralSynth::renderToWav(optA, darkMono).ok);

		ProceduralSynthOptions optB;
		optB.expression = QStringLiteral("saww(440*t)*0.5");
		optB.rightExpression = QStringLiteral("saww(443*t + 0.25)*0.5");
		optB.durationSec = 0.5;
		optB.normalize = false;
		QVERIFY(ProceduralSynth::renderToWav(optB, brightWide).ok);

		const AudioComparisonReport cmp = AudioAnalyzer::compareFiles(darkMono, brightWide);
		QVERIFY2(cmp.ok, qPrintable(cmp.error));
		QVERIFY(cmp.brightnessDiffHz < -500.0f); // reference is significantly brighter
		QVERIFY(cmp.stereoWidthDiff < -0.1f);    // reference is wider in stereo
		QVERIFY(!cmp.hints.isEmpty());
	}

	void timeWindowSlicingAndAssetMatch()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath("match-proj");
		QVERIFY(ProjectYamlFormat::scaffoldProject(projDir));

		// Synthesize two distinct project-local samples: a low sub kick and a bright hi-hat
		ProceduralSynthOptions kickOpt;
		kickOpt.expression = QStringLiteral("sin(tau*(120*exp(-18*t)+50)*t)*env(0.002,0.2)");
		kickOpt.durationSec = 0.4;
		QVERIFY(ProceduralSynth::renderToWav(kickOpt, QDir(projDir).filePath("samples/sub_kick.wav")).ok);

		ProceduralSynthOptions hatOpt;
		hatOpt.expression = QStringLiteral("noise()*env(0.001,0.05)");
		hatOpt.durationSec = 0.25;
		QVERIFY(ProceduralSynth::renderToWav(hatOpt, QDir(projDir).filePath("samples/bright_hat.wav")).ok);

		// Reference clip: first 0.4s is sub kick, next 0.4s is noisy hat
		const QString refPath = tmp.filePath("ref_slice.wav");
		ProceduralSynthOptions refOpt;
		refOpt.expression = QStringLiteral("t < 0.4 ? sin(tau*(115*exp(-18*t)+50)*t)*env(0.002,0.2) : noise()*0.5");
		refOpt.durationSec = 0.8;
		QVERIFY(ProceduralSynth::renderToWav(refOpt, refPath).ok);

		// Match only the first 0.0s..0.35s slice -> should rank sub_kick.wav first!
		QString err;
		const auto matches = AssetIndex::matchAssets(
			refPath, QStringLiteral("sample"), QString(), 5, 0.0, 0.35, projDir, &err);
		QVERIFY2(err.isEmpty(), qPrintable(err));
		QVERIFY(!matches.empty());
		QCOMPARE(matches[0].asset.name, QStringLiteral("sub_kick.wav"));
		QCOMPARE(matches[0].asset.scope, QStringLiteral("project"));
		QCOMPARE(matches[0].asset.relativePath, QStringLiteral("samples/sub_kick.wav"));
	}

	void missingFileSafeAndSynthFiltersAndCompare()
	{
		using namespace lmms;

		// Non-existent file must fail gracefully without Engine::init()
		const AudioAnalysisReport bad = AudioAnalyzer::analyzeFile(QStringLiteral("/tmp/nonexistent_audio_xyz.wav"));
		QVERIFY(!bad.ok);

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString pinkWav = tmp.filePath("pink_lp_loop.wav");
		ProceduralSynthOptions po;
		po.expression = QStringLiteral("lp(pink(), 1000) * 0.5");
		po.rightExpression = QStringLiteral("lp(pink(), 1000) * 0.5");
		po.durationSec = 0.5;
		po.highpassHz = 60.0;
		po.fadeLoopSec = 0.05;
		const ProceduralSynthResult pr = ProceduralSynth::renderToWav(po, pinkWav);
		QVERIFY2(pr.ok, qPrintable(pr.error));
		QCOMPARE(pr.framesRendered, 22050);

		const AudioComparisonReport selfCmp = AudioAnalyzer::compareFiles(pinkWav, pinkWav);
		QVERIFY(selfCmp.ok);
		QVERIFY(selfCmp.similarity > 0.99f);

		const QString dryWav = tmp.filePath("dry_sine.wav");
		ProceduralSynthOptions dOpt;
		dOpt.expression = QStringLiteral("sin(tau*220*t)*env(0.01,0.08)");
		dOpt.durationSec = 0.5;
		dOpt.normalize = false;
		QVERIFY(ProceduralSynth::renderToWav(dOpt, dryWav).ok);

		const AudioComparisonReport diffCmp = AudioAnalyzer::compareFiles(dryWav, pinkWav);
		QVERIFY(diffCmp.ok);
		QVERIFY(diffCmp.similarity < 0.8f);
		QVERIFY(diffCmp.tailDecayDiffMs < 0.0f); // candidate (short sine) - reference (sustained pink) < 0
	}

	void powerSpectralCentroidAndShortOneShotRef()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		// Bass-heavy mix (strong 55 Hz sub + quiet 12 kHz hat tone): power centroid must stay
		// consistent with the low-end energy instead of spiking to >5 kHz like magnitude centroid did.
		const QString bassHeavyWav = tmp.filePath("bass_heavy.wav");
		ProceduralSynthOptions bhOpt;
		bhOpt.expression = QStringLiteral("sin(tau*55*t)*0.75 + sin(tau*12000*t)*0.08");
		bhOpt.durationSec = 0.6;
		bhOpt.normalize = false;
		QVERIFY(ProceduralSynth::renderToWav(bhOpt, bassHeavyWav).ok);

		const AudioAnalysisReport bhRep = AudioAnalyzer::analyzeFile(bassHeavyWav);
		QVERIFY2(bhRep.ok, qPrintable(bhRep.error));
		QVERIFY2(bhRep.spectralCentroidHz < 600.0f,
			qPrintable(QStringLiteral("Expected power centroid < 600 Hz, got %1").arg(bhRep.spectralCentroidHz)));

		// Short percussive one-shot (< 2s) must not fabricate default BPM=120 or key="C major"
		const QString kickWav = tmp.filePath("kick_oneshot.wav");
		ProceduralSynthOptions kOpt;
		kOpt.expression = QStringLiteral("sin(tau*(130*exp(-22*t)+48)*t)*env(0.002,0.22)");
		kOpt.durationSec = 0.32;
		kOpt.normalize = true;
		QVERIFY(ProceduralSynth::renderToWav(kOpt, kickWav).ok);

		const ReferenceAnalysisReport ref = AudioAnalyzer::analyzeReference(kickWav, ReferenceRole::Drums);
		QVERIFY2(ref.ok, qPrintable(ref.error));
		QCOMPARE(ref.estimatedBpm, 0.0f);
		QVERIFY(ref.detectedKey.isEmpty());
	}
};

QTEST_GUILESS_MAIN(AudioAnalyzerTest)
#include "AudioAnalyzerTest.moc"
