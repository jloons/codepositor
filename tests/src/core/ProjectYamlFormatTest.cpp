/*
 * ProjectYamlFormatTest.cpp - Unit tests for 2-stage YAML project compiler & writer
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

#include "ProjectYamlFormat.h"

#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class ProjectYamlFormatTest : public QObject
{
	Q_OBJECT
private slots:
	void scaffoldCompileAndInspect()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath("test-song");

		QString err;
		QVERIFY2(ProjectYamlFormat::scaffoldProject(projDir, "Test Song", "default", &err), qPrintable(err));
		QVERIFY(ProjectYamlFormat::isProjectPath(projDir));
		QVERIFY(ProjectYamlFormat::isProjectPath(QDir(projDir).filePath("project.yaml")));
		QVERIFY(QFile::exists(QDir(projDir).filePath("SKILL.md")));
		QVERIFY(QFile::exists(QDir(projDir).filePath(".gitignore")));

		const YamlCompileResult compiled = ProjectYamlFormat::compileProject(projDir, false);
		QVERIFY(compiled.ok);
		QVERIFY(!compiled.compiledXml.isEmpty());
		QCOMPARE(compiled.bpm, 120.0f);

		const ProjectSummary summary = ProjectYamlFormat::inspectProject(projDir);
		QVERIFY(summary.ok);
		QCOMPARE(summary.name, QStringLiteral("Test Song"));
		QCOMPARE(summary.tracks.size(), std::size_t{1});
		QCOMPARE(summary.tracks[0].instrument, QStringLiteral("tripleoscillator"));
		QCOMPARE(summary.tracks[0].noteCount, 6);
	}

	void granularErrorDiagnosticsWithLineNumbers()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath("bad-clip");
		QVERIFY(ProjectYamlFormat::scaffoldProject(projDir));

		const QString clipPath = QDir(projDir).filePath("tracks/01_synth/clips/01_intro.yaml");
		QFile f(clipPath);
		QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
		f.write("name: Broken\n"
				"kind: midi\n"
				"position: \"1:1\"\n"
				"length: \"1b\"\n"
				"notes:\n"
				"  - { at: \"1:1\", note: H4, len: \"1/4\" }\n");
		f.close();

		const YamlCompileResult unitRes = ProjectYamlFormat::compileFile(projDir, clipPath);
		QVERIFY(!unitRes.ok);
		QVERIFY(!unitRes.diagnostics.empty());
		QCOMPARE(unitRes.diagnostics[0].line, 6);
		QVERIFY(unitRes.diagnostics[0].message.contains("H4"));
	}

	void detuneCurvesAndReusablePreset()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath("preset-song");
		QVERIFY(ProjectYamlFormat::scaffoldProject(projDir));

		// Save track preset locally
		QString presetPath;
		QString err;
		QVERIFY2(ProjectYamlFormat::savePresetFromTrack(projDir, "01_synth", "Warm Lead", false, &presetPath, &err),
			qPrintable(err));
		QVERIFY(QFile::exists(presetPath));

		// Add a second track referencing the saved preset + a note with detune curve
		QDir(projDir).mkpath("tracks/02_lead/clips");
		QFile tf(QDir(projDir).filePath("tracks/02_lead/track.yaml"));
		QVERIFY(tf.open(QIODevice::WriteOnly | QIODevice::Text));
		tf.write("name: Lead Copy\n"
				 "type: instrument\n"
				 "preset: presets/warm_lead.preset.yaml\n"
				 "vol: 95\n");
		tf.close();

		QFile cf(QDir(projDir).filePath("tracks/02_lead/clips/01_glide.yaml"));
		QVERIFY(cf.open(QIODevice::WriteOnly | QIODevice::Text));
		cf.write("name: Glide\n"
				 "kind: midi\n"
				 "position: \"1:1\"\n"
				 "length: \"1b\"\n"
				 "notes:\n"
				 "  - at: \"1:1\"\n"
				 "    note: C4\n"
				 "    len: \"1/2\"\n"
				 "    detune:\n"
				 "      - { at: \"0\", semitones: 0.0 }\n"
				 "      - { at: \"1/4\", semitones: 12.0 }\n");
		cf.close();

		const YamlCompileResult compiled = ProjectYamlFormat::compileProject(projDir, false);
		QVERIFY(compiled.ok);

		QDomDocument doc;
		QVERIFY(doc.setContent(compiled.compiledXml));
		QCOMPARE(doc.elementsByTagName("track").count(), 2);
		QVERIFY(doc.elementsByTagName("automationclip").count() >= 1);
	}

	void roundTripImportModernLmmsDemo()
	{
		using namespace lmms;

		// Locate factory demo project (modern 1.2.0 .mmp)
		const QString demoPath = QStringLiteral(LMMS_SOURCE_DIR)
			+ QStringLiteral("/data/projects/demos/StrictProduction-DearJonDoe.mmp");
		if (!QFile::exists(demoPath))
		{
			QSKIP("Demo project file not found in source tree");
		}

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString importedDir = tmp.filePath("dear-jon-doe");

		QString err;
		QVERIFY2(ProjectYamlFormat::importModernLmmsProject(demoPath, importedDir, &err), qPrintable(err));

		const YamlCompileResult recompiled = ProjectYamlFormat::compileProject(importedDir, true);
		QVERIFY2(recompiled.ok, recompiled.diagnostics.empty() ? "compile failed"
			: qPrintable(recompiled.diagnostics[0].message));
		QCOMPARE(recompiled.bpm, 87.0f);
		QVERIFY(!recompiled.compiledXml.isEmpty());
	}

	void sampleValidationCycleDetectionAndGroove()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath("strict-checks");
		QVERIFY(ProjectYamlFormat::scaffoldProject(projDir, QStringLiteral("StrictChecks")));

		// Check SKILL.md uses uppercase O1/O2
		QFile skillFile(QDir(projDir).filePath("SKILL.md"));
		QVERIFY(skillFile.open(QIODevice::ReadOnly | QIODevice::Text));
		const QString skillText = QString::fromUtf8(skillFile.readAll());
		QVERIFY(skillText.contains(QStringLiteral("O1:")));
		QVERIFY(!skillText.contains(QStringLiteral("o1:")));

		// Test groove CLI helper on starter clip
		const QString clipPath = QDir(projDir).filePath("tracks/01_synth/clips/01_intro.yaml");
		int modified = 0;
		QString err;
		QVERIFY2(ProjectYamlFormat::applyGrooveToClipFile(clipPath, 0.62, 6.0, 8, 120.0,
			QStringLiteral("1/8"), 42u, &modified, &err), qPrintable(err));
		QVERIFY(modified > 0);

		// Introduce a mixer send cycle and missing sample src
		QFile m1(QDir(projDir).filePath("mixer/01_a.yaml"));
		QVERIFY(m1.open(QIODevice::WriteOnly | QIODevice::Text));
		m1.write("index: 1\nname: A\nvolume: 1.0\nsends:\n  - {channel: 2, amount: 1.0}\n");
		m1.close();
		QFile m2(QDir(projDir).filePath("mixer/02_b.yaml"));
		QVERIFY(m2.open(QIODevice::WriteOnly | QIODevice::Text));
		m2.write("index: 2\nname: B\nvolume: 1.0\nsends:\n  - {channel: 1, amount: 1.0}\n");
		m2.close();

		QFile tf(QDir(projDir).filePath("tracks/01_synth/track.yaml"));
		QVERIFY(tf.open(QIODevice::WriteOnly | QIODevice::Text));
		tf.write("name: Missing Sampler\ntype: instrument\ninstrument: audiofileprocessor\nparams:\n  src: samples/missing.wav\n");
		tf.close();

		const YamlCompileResult compiled = ProjectYamlFormat::compileProject(projDir, false);
		QVERIFY(!compiled.ok);
		bool sawCycle = false;
		bool sawMissing = false;
		for (const auto& d : compiled.diagnostics)
		{
			if (d.message.contains(QStringLiteral("Cycle detected"))) { sawCycle = true; }
			if (d.message.contains(QStringLiteral("missing.wav"))) { sawMissing = true; }
		}
		QVERIFY(sawCycle);
		QVERIFY(sawMissing);
	}

	void logarithmicChildFlatteningAndAutoJoId()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath("log-models");
		QVERIFY(ProjectYamlFormat::scaffoldProject(projDir, QStringLiteral("LogModels")));

		// Write mixer channel using child nodes without explicit id:
		QFile mf(QDir(projDir).filePath("mixer/00_master.yaml"));
		QVERIFY(mf.open(QIODevice::WriteOnly | QIODevice::Text));
		mf.write(
			"index: 0\n"
			"name: Master\n"
			"volume: 1.0\n"
			"fx_chain:\n"
			"  enabled: true\n"
			"  effects:\n"
			"    - name: compressor\n"
			"      on: true\n"
			"      wet: 1.0\n"
			"      controls:\n"
			"        - tag: CompressorControls\n"
			"          attrs: {mix: 100}\n"
			"          children:\n"
			"            - tag: threshold\n"
			"              attrs: {value: -16, scale_type: log}\n"
			"            - tag: ratio\n"
			"              attrs: {value: 3.5, scale_type: log}\n");
		mf.close();

		const YamlCompileResult compiled = ProjectYamlFormat::compileProject(projDir, false);
		QVERIFY2(compiled.ok, qPrintable(compiled.diagnostics.empty() ? "" : compiled.diagnostics[0].message));

		// Verify auto-assigned distinct non-zero JO-IDs
		QDomDocument doc;
		QVERIFY(doc.setContent(compiled.compiledXml));
		const QDomNodeList threshNodes = doc.elementsByTagName(QStringLiteral("threshold"));
		const QDomNodeList ratioNodes = doc.elementsByTagName(QStringLiteral("ratio"));
		QCOMPARE(threshNodes.count(), 1);
		QCOMPARE(ratioNodes.count(), 1);
		const int tid = threshNodes.at(0).toElement().attribute(QStringLiteral("id")).toInt();
		const int rid = ratioNodes.at(0).toElement().attribute(QStringLiteral("id")).toInt();
		QVERIFY(tid > 0);
		QVERIFY(rid > 0);
		QVERIFY(tid != rid);

		// Decompile back to YAML -> non-automated log child models should flatten into attrs:
		const QString roundTripDir = tmp.filePath("log-models-rt");
		DataFile df(compiled.compiledXml);
		QString err;
		QVERIFY2(ProjectYamlFormat::writeProjectFromDataFile(df, roundTripDir, &err, false), qPrintable(err));

		QFile rtMixer(QDir(roundTripDir).filePath("mixer/00_master.yaml"));
		QVERIFY(rtMixer.open(QIODevice::ReadOnly | QIODevice::Text));
		const QString rtText = QString::fromUtf8(rtMixer.readAll());
		QVERIFY(rtText.contains(QStringLiteral("threshold: -16")));
		QVERIFY(rtText.contains(QStringLiteral("ratio: 3.5")));
		QVERIFY(!rtText.contains(QStringLiteral("scale_type")));
	}
};

QTEST_GUILESS_MAIN(ProjectYamlFormatTest)
#include "ProjectYamlFormatTest.moc"
