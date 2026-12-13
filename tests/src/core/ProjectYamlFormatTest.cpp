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

#include "AutomationClip.h"
#include "CodepositorCli.h"
#include "Engine.h"
#include "ProjectYamlFormat.h"
#include "Song.h"
#include "Track.h"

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

	void bidirectionalAutomationTargetsAndListTargets()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath("auto-song");
		QVERIFY(ProjectYamlFormat::scaffoldProject(projDir, QStringLiteral("AutoSong")));

		// Enable filter on starter track
		QFile tf(QDir(projDir).filePath("tracks/01_synth/track.yaml"));
		QVERIFY(tf.open(QIODevice::WriteOnly | QIODevice::Text));
		tf.write(
			"name: Lead Synth\n"
			"type: instrument\n"
			"instrument: tripleoscillator\n"
			"vol: 70\n"
			"mixer_channel: 0\n"
			"params:\n"
			"  wavetype0: 2\n"
			"  vol0: 55\n"
			"eldata:\n"
			"  attrs:\n"
			"    fwet: 1\n"
			"    ftype: 0\n"
			"    fcut: 450\n"
			"    fres: 0.7\n");
		tf.close();

		// Add automation track targeting eldata/fcut, track vol, mixer volume, and project bpm
		QDir(projDir).mkpath("tracks/02_auto/clips");
		QFile atf(QDir(projDir).filePath("tracks/02_auto/track.yaml"));
		QVERIFY(atf.open(QIODevice::WriteOnly | QIODevice::Text));
		atf.write("name: Automation\ntype: automation\n");
		atf.close();

		QFile acf(QDir(projDir).filePath("tracks/02_auto/clips/01_sweep.yaml"));
		QVERIFY(acf.open(QIODevice::WriteOnly | QIODevice::Text));
		acf.write(
			"name: Filter Sweep\n"
			"kind: automation\n"
			"position: \"1:1\"\n"
			"length: \"2b\"\n"
			"progression: linear\n"
			"targets:\n"
			"  - tracks/01_synth/eldata/fcut\n"
			"  - tracks/01_synth/vol\n"
			"  - mixer/0/volume\n"
			"  - project/bpm\n"
			"points:\n"
			"  - {at: \"1:1\", value: 450}\n"
			"  - {at: \"2:4\", value: 3600}\n");
		acf.close();

		QFile pf(QDir(projDir).filePath("project.yaml"));
		QVERIFY(pf.open(QIODevice::WriteOnly | QIODevice::Text));
		pf.write("format_version: 1\nname: AutoSong\nbpm: 110\ntime_signature: \"4/4\"\nmaster_volume: 100\ntracks:\n  - 01_synth\n  - 02_auto\n");
		pf.close();

		const YamlCompileResult compiled = ProjectYamlFormat::compileProject(projDir, false);
		QVERIFY2(compiled.ok, qPrintable(compiled.diagnostics.empty() ? "" : compiled.diagnostics[0].message));

		// Load into live LMMS Song and verify all 4 AutomatableModel* objects actually resolve
		Engine::init(true);
		Song* song = Engine::getSong();
		song->loadProject(projDir);

		AutomationClip* loadedAutoClip = nullptr;
		for (Track* tr : song->tracks())
		{
			if (tr->type() == Track::Type::Automation)
			{
				for (Clip* c : tr->getClips())
				{
					loadedAutoClip = dynamic_cast<AutomationClip*>(c);
				}
			}
		}
		QVERIFY(loadedAutoClip != nullptr);
		QCOMPARE(loadedAutoClip->objects().size(), 4);

		// Verify listAutomationTargets discovers tracks/01_synth/eldata/fcut and project/bpm
		const auto targets = ProjectYamlFormat::listAutomationTargets(song, compiled.trackSlugs);
		bool foundFcut = false;
		bool foundBpm = false;
		for (const auto& ti : targets)
		{
			if (ti.target == QStringLiteral("tracks/01_synth/eldata/fcut")) { foundFcut = true; }
			if (ti.target == QStringLiteral("project/bpm")) { foundBpm = true; }
		}
		QVERIFY(foundFcut);
		QVERIFY(foundBpm);

		// Save back to YAML via Song (GUI round-trip) and verify semantic targets survive
		const QString rtDir = tmp.filePath("auto-song-rt");
		QVERIFY(QDir().mkpath(rtDir));
		QVERIFY(song->saveProjectFile(rtDir, false));

		QFile rtClip(QDir(rtDir).filePath("tracks/02_automation/clips/01_filter_sweep.yaml"));
		QVERIFY(rtClip.open(QIODevice::ReadOnly | QIODevice::Text));
		const QString rtClipText = QString::fromUtf8(rtClip.readAll());
		QVERIFY(rtClipText.contains(QStringLiteral("tracks/01_lead_synth/eldata/fcut")));
		QVERIFY(rtClipText.contains(QStringLiteral("tracks/01_lead_synth/vol")));
		QVERIFY(rtClipText.contains(QStringLiteral("mixer/00_master/volume")));
		QVERIFY(rtClipText.contains(QStringLiteral("project/bpm")));
		QVERIFY(!rtClipText.contains(QStringLiteral("id:")));

		// Reload the round-tripped YAML project and confirm all 4 links still resolve
		song->loadProject(rtDir);
		AutomationClip* reloadedClip = nullptr;
		for (Track* tr : song->tracks())
		{
			if (tr->type() == Track::Type::Automation)
			{
				for (Clip* c : tr->getClips())
				{
					reloadedClip = dynamic_cast<AutomationClip*>(c);
				}
			}
		}
		QVERIFY(reloadedClip != nullptr);
		QCOMPARE(reloadedClip->objects().size(), 4);
		Engine::destroy();

		// Invalid target must produce a compile error (no silent failure)
		QFile badClip(QDir(projDir).filePath("tracks/02_auto/clips/01_sweep.yaml"));
		QVERIFY(badClip.open(QIODevice::WriteOnly | QIODevice::Text));
		badClip.write(
			"name: Bad Sweep\n"
			"kind: automation\n"
			"position: \"1:1\"\n"
			"length: \"2b\"\n"
			"targets: [\"tracks/01_synth/instrumenttrack\"]\n"
			"points:\n"
			"  - {at: \"1:1\", value: 1}\n");
		badClip.close();

		const YamlCompileResult badRes = ProjectYamlFormat::compileProject(projDir, false);
		QVERIFY(!badRes.ok);
		bool sawUnresolved = false;
		for (const auto& d : badRes.diagnostics)
		{
			if (d.message.contains(QStringLiteral("Unresolved automation target"))) { sawUnresolved = true; }
		}
		QVERIFY(sawUnresolved);
	}

	void testV040CliHelpAndSkillParity()
	{
		using namespace lmms;
		const QString skill = ProjectYamlFormat::defaultAgentSkillText();
		QVERIFY(!skill.isEmpty());
		QVERIFY(skill.contains(QStringLiteral("sustain:")));
		QVERIFY(!skill.contains(QStringLiteral("sust:")));
		QVERIFY(skill.contains(QStringLiteral("LfoFrequency")));
		QVERIFY(!skill.contains(QStringLiteral("LfoTime")));

		const QString fullHelp = CodepositorCli::formatGlobalHelp();
		const int usageIdx = fullHelp.indexOf(QStringLiteral("Usage:"));
		QVERIFY(usageIdx >= 0);
		const QString canonicalUsageBlock = fullHelp.mid(usageIdx).trimmed();

		const int beginIdx = skill.indexOf(QStringLiteral("<!-- BEGIN CLI_HELP -->"));
		const int endIdx = skill.indexOf(QStringLiteral("<!-- END CLI_HELP -->"));
		QVERIFY(beginIdx >= 0);
		QVERIFY(endIdx > beginIdx);
		const QString skillHelpSection = skill.mid(beginIdx, endIdx - beginIdx);
		QVERIFY2(skillHelpSection.contains(canonicalUsageBlock),
			"data/agent/SKILL.md CLI help block is out of sync with CodepositorCli::formatGlobalHelp()");
	}

	void testV040TemplatesQuotingAndEldataTarget()
	{
		using namespace lmms;
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath(QStringLiteral("hiphop_demo"));

		// Unknown template must fail cleanly
		QString err;
		QVERIFY(!ProjectYamlFormat::scaffoldProject(projDir, QStringLiteral("Demo"), QStringLiteral("invalid_tpl"), &err));
		QVERIFY(err.contains(QStringLiteral("Unknown project template")));

		// Electronic template scaffolds and compiles cleanly with YAML 1.1 quoted bar:beat
		const QString elecDir = tmp.filePath(QStringLiteral("elec_demo"));
		QVERIFY(ProjectYamlFormat::scaffoldProject(elecDir, QStringLiteral("Elec Demo"), QStringLiteral("electronic"), &err));
		const YamlCompileResult compiled = ProjectYamlFormat::compileProject(elecDir, false);
		QVERIFY2(compiled.ok, "Electronic template failed to compile");

		QFile clipFile(QDir(elecDir).filePath(QStringLiteral("tracks/01_kick/clips/01_beat.yaml")));
		QVERIFY(clipFile.open(QIODevice::ReadOnly | QIODevice::Text));
		const QString clipText = QString::fromUtf8(clipFile.readAll());
		QVERIFY(clipText.contains(QStringLiteral("position: \"1:1\"")));
		QVERIFY(clipText.contains(QStringLiteral("at: \"1:1\"")));

		// Rename mixer 4 display name so filename (04_reverb_aux) differs from slug(name) (04_dark_hall)
		QFile m4(QDir(elecDir).filePath(QStringLiteral("mixer/04_reverb_aux.yaml")));
		QVERIFY(m4.open(QIODevice::WriteOnly | QIODevice::Text));
		m4.write("index: 4\nname: Dark Hall\nvolume: 0.7\nsends:\n  - {channel: 0, amount: 1.0}\n");
		m4.close();

		// Automation clip referencing mixer filename alias must compile cleanly
		QVERIFY(QDir(elecDir).mkpath(QStringLiteral("tracks/04_auto/clips")));
		QFile autoTrack(QDir(elecDir).filePath(QStringLiteral("tracks/04_auto/track.yaml")));
		QVERIFY(autoTrack.open(QIODevice::WriteOnly | QIODevice::Text));
		autoTrack.write("name: Auto\ntype: automation\n");
		autoTrack.close();

		QFile autoClip(QDir(elecDir).filePath(QStringLiteral("tracks/04_auto/clips/01_mix.yaml")));
		QVERIFY(autoClip.open(QIODevice::WriteOnly | QIODevice::Text));
		autoClip.write(
			"name: Aux Vol\nkind: automation\nposition: \"1:1\"\nlength: \"2b\"\n"
			"targets:\n  - \"mixer/04_reverb_aux/volume\"\n"
			"points:\n  - {at: \"1:1\", value: 0.5}\n  - {at: \"2:1\", value: 0.8}\n");
		autoClip.close();

		const YamlCompileResult okAlias = ProjectYamlFormat::compileProject(elecDir, false);
		QVERIFY2(okAlias.ok, "Mixer YAML filename alias failed to compile");

		// Invalid eldata/elvol/sust target must fail with 'sustain' hint
		QVERIFY(autoClip.open(QIODevice::WriteOnly | QIODevice::Text));
		autoClip.write(
			"name: Bad Sust\nkind: automation\nposition: \"1:1\"\nlength: \"2b\"\n"
			"targets:\n  - \"tracks/02_bass/eldata/elvol/sust\"\n"
			"points:\n  - {at: \"1:1\", value: 0.5}\n");
		autoClip.close();

		const YamlCompileResult badSust = ProjectYamlFormat::compileProject(elecDir, false);
		QVERIFY(!badSust.ok);
		bool sawSustainHint = false;
		for (const auto& d : badSust.diagnostics)
		{
			if (d.message.contains(QStringLiteral("did you mean 'sustain'?"))) { sawSustainHint = true; }
		}
		QVERIFY(sawSustainHint);
	}

	void declarativeWaveShaperCurveSynthesis()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath(QStringLiteral("ws_demo"));
		QVERIFY(ProjectYamlFormat::scaffoldProject(projDir));

		// Valid declarative curve + drive on master waveshaper
		QFile masterFile(QDir(projDir).filePath(QStringLiteral("mixer/00_master.yaml")));
		QVERIFY(masterFile.open(QIODevice::WriteOnly | QIODevice::Text));
		masterFile.write(
			"index: 0\nname: Master\nvolume: 1.0\n"
			"fx_chain:\n  enabled: true\n  effects:\n"
			"    - name: waveshaper\n      on: true\n      wet: 1.0\n"
			"      controls:\n"
			"        - tag: waveshapercontrols\n"
			"          attrs: {inputGain: 1.5, outputGain: 0.9, curve: tanh, drive: 4.0}\n");
		masterFile.close();

		const YamlCompileResult res = ProjectYamlFormat::compileProject(projDir, false);
		QVERIFY2(res.ok, "Declarative waveshaper curve failed to compile");

		QDomDocument doc;
		QVERIFY(doc.setContent(res.compiledXml));
		const QDomElement ws = doc.elementsByTagName(QStringLiteral("waveshapercontrols")).at(0).toElement();
		QVERIFY(!ws.isNull());
		QVERIFY(!ws.hasAttribute(QStringLiteral("curve")));
		QVERIFY(!ws.hasAttribute(QStringLiteral("drive")));
		QVERIFY(ws.hasAttribute(QStringLiteral("waveShape")));

		const QByteArray decoded = QByteArray::fromBase64(ws.attribute(QStringLiteral("waveShape")).toLatin1());
		QCOMPARE(decoded.size(), static_cast<int>(200 * sizeof(float)));
		const auto* lut = reinterpret_cast<const float*>(decoded.constData());
		// tanh(4.0 * 0.5) / tanh(4.0) ~= 0.9647 (significantly boosted above linear 0.5)
		QVERIFY(lut[99] > 0.90f && lut[99] <= 1.0f);
		QVERIFY(std::fabs(lut[199] - 1.0f) < 1e-4f);

		// Conflict: both curve and raw waveShape must error
		QVERIFY(masterFile.open(QIODevice::WriteOnly | QIODevice::Text));
		masterFile.write(
			"index: 0\nname: Master\nvolume: 1.0\n"
			"fx_chain:\n  enabled: true\n  effects:\n"
			"    - name: waveshaper\n      on: true\n      wet: 1.0\n"
			"      controls:\n"
			"        - tag: waveshapercontrols\n"
			"          attrs: {curve: softclip, waveShape: AAAA}\n");
		masterFile.close();
		const YamlCompileResult conflictRes = ProjectYamlFormat::compileProject(projDir, false);
		QVERIFY(!conflictRes.ok);

		// Invalid curve name must error
		QVERIFY(masterFile.open(QIODevice::WriteOnly | QIODevice::Text));
		masterFile.write(
			"index: 0\nname: Master\nvolume: 1.0\n"
			"fx_chain:\n  enabled: true\n  effects:\n"
			"    - name: waveshaper\n      on: true\n      wet: 1.0\n"
			"      controls:\n"
			"        - tag: waveshapercontrols\n"
			"          attrs: {curve: unknown_shape, drive: 2.0}\n");
		masterFile.close();
		const YamlCompileResult badCurveRes = ProjectYamlFormat::compileProject(projDir, false);
		QVERIFY(!badCurveRes.ok);
	}

	void sidechainAutomationClipCompilation()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath(QStringLiteral("sc_demo"));
		QVERIFY(ProjectYamlFormat::scaffoldProject(projDir, QStringLiteral("SC Demo"), QStringLiteral("electronic")));

		QVERIFY(QDir(projDir).mkpath(QStringLiteral("tracks/05_sidechain/clips")));
		QFile scTrack(QDir(projDir).filePath(QStringLiteral("tracks/05_sidechain/track.yaml")));
		QVERIFY(scTrack.open(QIODevice::WriteOnly | QIODevice::Text));
		scTrack.write("name: Sidechain\ntype: automation\n");
		scTrack.close();

		QFile scClip(QDir(projDir).filePath(QStringLiteral("tracks/05_sidechain/clips/01_pump.yaml")));
		QVERIFY(scClip.open(QIODevice::WriteOnly | QIODevice::Text));
		scClip.write(
			"name: electronic/sidechain-pump\n"
			"kind: automation\n"
			"position: \"1:1\"\n"
			"length: \"1b\"\n"
			"progression: cubic\n"
			"targets:\n"
			"  - mixer/02_bass/volume\n"
			"points:\n"
			"  - {at: \"1:1\", value: 0.55}\n"
			"  - {at: \"1:1.75\", value: 1}\n"
			"  - {at: \"1:2\", value: 0.55}\n"
			"  - {at: \"1:2.75\", value: 1}\n");
		scClip.close();

		const YamlCompileResult res = ProjectYamlFormat::compileProject(projDir, false);
		QVERIFY2(res.ok, "Sidechain automation clip failed to compile");
		QDomDocument doc;
		QVERIFY(doc.setContent(res.compiledXml));
		QVERIFY(doc.elementsByTagName(QStringLiteral("automationclip")).count() >= 1);
	}
};

QTEST_GUILESS_MAIN(ProjectYamlFormatTest)
#include "ProjectYamlFormatTest.moc"
