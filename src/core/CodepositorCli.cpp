/*
 * CodepositorCli.cpp - Command-line interface dispatcher for Codepositor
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

#include "CodepositorCli.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QEventLoop>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QTextStream>

#include <yaml-cpp/yaml.h>

#include "AssetIndex.h"
#include "AudioAnalyzer.h"
#include "AutomatableModel.h"
#include "ComboBoxModel.h"
#include "ConfigManager.h"
#include "Effect.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MusicalNotation.h"
#include "OutputSettings.h"
#include "Plugin.h"
#include "PluginFactory.h"
#include "ProceduralSynth.h"
#include "ProjectRenderer.h"
#include "ProjectYamlFormat.h"
#include "RenderManager.h"
#include "Song.h"
#include "Timeline.h"
#include "Track.h"
#include "lmmsversion.h"
#include "versioninfo.h"

namespace lmms
{

namespace
{

std::string toStd(const QString& s)
{
	const QByteArray b = s.toUtf8();
	return std::string(b.constData(), static_cast<std::size_t>(b.size()));
}

double round2(double v)
{
	return std::round(v * 100.0) / 100.0;
}

OutputFormat extractFormat(QStringList& args)
{
	OutputFormat fmt = OutputFormat::Yaml;
	for (int i = 0; i < args.size();)
	{
		if (args[i] == QStringLiteral("--json"))
		{
			fmt = OutputFormat::Json;
			args.removeAt(i);
		}
		else if (args[i] == QStringLiteral("--format") && i + 1 < args.size())
		{
			const QString val = args[i + 1].trimmed().toLower();
			if (val == QStringLiteral("json")) { fmt = OutputFormat::Json; }
			else if (val == QStringLiteral("yaml")) { fmt = OutputFormat::Yaml; }
			else { ++i; continue; } // leave audio format (-f wav/mp3) intact for render
			args.removeAt(i);
			args.removeAt(i);
		}
		else
		{
			++i;
		}
	}
	return fmt;
}

QString takeOptionValue(QStringList& args, const QString& longOpt, const QString& shortOpt = QString())
{
	for (int i = 0; i < args.size(); ++i)
	{
		if ((args[i] == longOpt || (!shortOpt.isEmpty() && args[i] == shortOpt)) && i + 1 < args.size())
		{
			const QString val = args[i + 1];
			args.removeAt(i);
			args.removeAt(i);
			return val;
		}
	}
	return QString();
}

bool takeFlag(QStringList& args, const QString& longOpt, const QString& shortOpt = QString())
{
	for (int i = 0; i < args.size(); ++i)
	{
		if (args[i] == longOpt || (!shortOpt.isEmpty() && args[i] == shortOpt))
		{
			args.removeAt(i);
			return true;
		}
	}
	return false;
}

void writeOut(const YAML::Node& node, OutputFormat fmt)
{
	QTextStream out(stdout);
	out << ProjectYamlFormat::serializeOutput(node, fmt);
}

YAML::Node diagnosticsToYaml(const std::vector<YamlDiagnostic>& diagnostics)
{
	YAML::Node seq(YAML::NodeType::Sequence);
	for (const auto& d : diagnostics)
	{
		YAML::Node item(YAML::NodeType::Map);
		item["severity"] = (d.severity == YamlDiagnostic::Severity::Error ? "error" : "warning");
		item["file"] = toStd(d.file);
		if (d.line > 0) { item["line"] = d.line; }
		if (d.column > 0) { item["column"] = d.column; }
		item["message"] = toStd(d.message);
		seq.push_back(item);
	}
	return seq;
}

YAML::Node eqBandsToYaml(const EqBandsDb& eq)
{
	YAML::Node m(YAML::NodeType::Map);
	m.SetStyle(YAML::EmitterStyle::Flow);
	m["sub"] = round2(eq.sub);
	m["bass"] = round2(eq.bass);
	m["low_mid"] = round2(eq.lowMid);
	m["mid"] = round2(eq.mid);
	m["upper_mid"] = round2(eq.upperMid);
	m["presence"] = round2(eq.presence);
	m["air"] = round2(eq.air);
	return m;
}

YAML::Node analysisToYaml(const AudioAnalysisReport& rep)
{
	YAML::Node n(YAML::NodeType::Map);
	n["duration_sec"] = round2(rep.durationSec);
	n["sample_rate"] = rep.sampleRate;
	n["silent"] = rep.isSilent;
	n["peak_db"] = round2(rep.peakDb);
	n["rms_db"] = round2(rep.rmsDb);
	n["lufs_approx_db"] = round2(rep.lufsApproxDb);
	n["clipping_samples"] = rep.clippingSamples;
	n["crest_factor_db"] = round2(rep.crestFactorDb);
	n["eq_bands_db"] = eqBandsToYaml(rep.eqBands);
	n["spectral_centroid_hz"] = round2(rep.spectralCentroidHz);
	n["spectral_rolloff_hz"] = round2(rep.spectralRolloffHz);
	n["harmonicity"] = round2(rep.harmonicity);
	n["thd_ratio"] = round2(rep.thdRatio);
	n["stereo_width"] = round2(rep.stereoWidth);
	n["lr_correlation"] = round2(rep.lrCorrelation);
	n["pan_balance"] = round2(rep.panBalance);
	n["attack_ms"] = round2(rep.attackMs);
	n["decay_ms"] = round2(rep.decayMs);
	n["tail_decay_ms"] = round2(rep.tailDecayMs);
	if (rep.delayPeriodMs > 0.0f)
	{
		n["delay_period_ms"] = round2(rep.delayPeriodMs);
		n["modulation_strength"] = round2(rep.modulationStrength);
	}
	if (rep.f0Hz > 0.0f)
	{
		n["f0_hz"] = round2(rep.f0Hz);
		n["detected_note"] = toStd(rep.detectedNote);
	}
	if (!rep.inferredTags.isEmpty())
	{
		YAML::Node tags(YAML::NodeType::Sequence);
		tags.SetStyle(YAML::EmitterStyle::Flow);
		for (const QString& t : rep.inferredTags) { tags.push_back(toStd(t)); }
		n["tags"] = tags;
	}
	return n;
}

YAML::Node assetEntryToYaml(const AssetEntry& e)
{
	YAML::Node n(YAML::NodeType::Map);
	n["scope"] = toStd(e.scope);
	n["kind"] = toStd(e.kind);
	n["category"] = toStd(e.category);
	n["name"] = toStd(e.name);
	n["path"] = toStd(e.relativePath);
	if (e.hasAcoustics)
	{
		n["duration_sec"] = round2(e.durationSec);
		n["centroid_hz"] = round2(e.spectralCentroidHz);
		n["decay_ms"] = round2(e.decayMs);
		n["sub_ratio"] = round2(e.bandEnergyRatio[0] + e.bandEnergyRatio[1]);
		n["harmonicity"] = round2(e.harmonicity);
		if (!e.detectedNote.isEmpty()) { n["note"] = toStd(e.detectedNote); }
	}
	if (!e.tags.isEmpty())
	{
		YAML::Node tags(YAML::NodeType::Sequence);
		tags.SetStyle(YAML::EmitterStyle::Flow);
		for (const QString& t : e.tags) { tags.push_back(toStd(t)); }
		n["tags"] = tags;
	}
	return n;
}

bool renderProjectSync(const QString& inputPath, const QString& outputPath,
	ProjectRenderer::ExportFileFormat format, const OutputSettings& settings,
	bool stemsMode, const QString& barsSpec, const QString& tracksFilter, QString* errorOut)
{
	Engine::init(true);
	Song* song = Engine::getSong();

	QTemporaryDir tmpDir;
	QString loadPath = inputPath;
	if (ProjectYamlFormat::isProjectPath(inputPath))
	{
		std::vector<YamlDiagnostic> diags;
		const auto df = ProjectYamlFormat::loadAsDataFile(inputPath, &diags, false);
		if (!df)
		{
			if (errorOut)
			{
				*errorOut = diags.empty() ? QStringLiteral("Failed to compile YAML project")
					: QStringLiteral("%1:%2: %3").arg(diags[0].file).arg(diags[0].line).arg(diags[0].message);
			}
			Engine::destroy();
			return false;
		}
		loadPath = tmpDir.filePath(QStringLiteral("compiled.mmp"));
		if (!df->writeFile(loadPath))
		{
			if (errorOut) { *errorOut = QStringLiteral("Failed to stage compiled project XML"); }
			Engine::destroy();
			return false;
		}
	}

	song->loadProject(loadPath);

	// Optional track filter (--tracks slug1,slug2)
	if (!tracksFilter.isEmpty())
	{
		std::set<QString> keep;
		for (const QString& part : tracksFilter.split(QLatin1Char(','), Qt::SkipEmptyParts))
		{
			keep.insert(part.trimmed().toLower());
		}
		const auto& tracks = song->tracks();
		for (std::size_t i = 0; i < tracks.size(); ++i)
		{
			Track* tr = tracks[i];
			if (tr->type() == Track::Type::Automation) { continue; }
			const QString slug = QStringLiteral("%1_%2")
				.arg(static_cast<int>(i + 1), 2, 10, QLatin1Char('0'))
				.arg(MusicalNotation::slugify(tr->name()));
			const QString plainSlug = MusicalNotation::slugify(tr->name());
			const bool matched = keep.count(slug) > 0 || keep.count(plainSlug) > 0
				|| keep.count(tr->name().toLower()) > 0;
			if (!matched) { tr->setMuted(true); }
		}
	}

	// Optional partial bar range (--bars START-END, 1-based inclusive)
	if (!barsSpec.isEmpty())
	{
		const QStringList parts = barsSpec.split(QLatin1Char('-'));
		const int startBar = std::max(1, parts[0].toInt());
		const int endBar = parts.size() > 1 ? std::max(startBar, parts[1].toInt()) : startBar;
		auto& tl = song->getTimeline(Song::PlayMode::Song);
		tl.setLoopPoints(TimePos(startBar - 1, 0), TimePos(endBar, 0));
		song->setRenderBetweenMarkers(true);
	}

	if (stemsMode)
	{
		QDir().mkpath(outputPath);
	}
	else
	{
		QDir().mkpath(QFileInfo(outputPath).absolutePath());
	}

	QEventLoop loop;
	auto rm = std::make_unique<RenderManager>(settings, format, outputPath);
	QObject::connect(rm.get(), &RenderManager::finished, &loop, &QEventLoop::quit);

	if (stemsMode) { rm->renderTracks(); }
	else { rm->renderProject(); }

	loop.exec();
	rm.reset();
	Engine::destroy();
	return true;
}

} // namespace

void CodepositorCli::printVersion(const char* executableName)
{
	std::printf("Codepositor %s\n(%s %s, Qt %s, %s)\n\n"
		"Build options:\n%s\n\n"
		"Copyright (c) %s\n\n"
		"This program is free software; you can redistribute it and/or\n"
		"modify it under the terms of the GNU General Public\n"
		"License as published by the Free Software Foundation; either\n"
		"version 2 of the License, or (at your option) any later version.\n\n"
		"Try \"%s --help\" for more information.\n",
		LMMS_VERSION,
		LMMS_BUILDCONF_PLATFORM,
		LMMS_BUILDCONF_MACHINE,
		QT_VERSION_STR,
		LMMS_BUILDCONF_COMPILER_VERSION,
		LMMS_BUILD_OPTIONS,
		LMMS_PROJECT_COPYRIGHT,
		executableName);
}

void CodepositorCli::printHelp()
{
	std::printf("Codepositor %s - Code-first music production CLI\n"
		"Copyright (c) %s\n\n"
		"Usage: codepositor <command> [options...]\n\n"
		"Project Commands:\n"
		"  init <dir> [--name <name>]           Create a new YAML project directory\n"
		"  open [dir]                           Launch codepositor-studio on a project\n"
		"  import <file.mmp|mmpz> <dir>         Import a modern LMMS (1.2+) project to YAML\n"
		"  import-midi <file.mid> --track <id>  Import a MIDI file into a YAML track clip\n"
		"  validate [dir] [--file <path>]       Validate YAML project or single file\n"
		"  inspect [dir]                        Print compact project overview\n\n"
		"Assets, Theory & Sound Design:\n"
		"  index [--rebuild]                    Build/refresh user and project asset indexes\n"
		"  search-assets [filters...]           Search 3-tier asset index (project/user/factory)\n"
		"  list-instruments                     List installed instrument plugins\n"
		"  list-effects                         List installed audio effect plugins\n"
		"  list-samples [--query <text>]        List available audio samples\n"
		"  describe-plugin <name>               Inspect plugin parameters, types, and ranges\n"
		"  theory <scale|chord> <expr>          Compute exact scale or chord notes\n"
		"  preset <save|install> ...            Manage reusable .preset.yaml assets\n"
		"  synth <expr> -o <out.wav>            Render math/floatbeat expression to WAV\n\n"
		"Build & Audio Verification:\n"
		"  render [dir] -o <out> [options...]   Export full audio, --stems, or --bars slice\n"
		"  analyze <audio|dir> [options...]     Analyze loudness, EQ bands, stereo & dynamics\n"
		"  analyze-ref <audio> [options...]     Extract BPM, rhythm, melody/chords & FX profile\n"
		"  match-assets <audio> [options...]    Find closest presets/samples by timbre\n"
		"  compare <a.wav> <b.wav> [options...] Diff EQ, stereo, reverb tail & dynamics\n\n"
		"Global Options:\n"
		"  --format <yaml|json>                 Output format (default: yaml)\n"
		"  --json                               Shorthand for --format json\n"
		"  -h, --help                           Show this help message and exit\n"
		"  -v, --version                        Show version information and exit\n",
		LMMS_VERSION,
		LMMS_PROJECT_COPYRIGHT);
}

int CodepositorCli::run(int argc, char** argv)
{
	if (argc < 2)
	{
		printHelp();
		return EXIT_SUCCESS;
	}

	QCoreApplication app(argc, argv);
	QCoreApplication::setApplicationName(QStringLiteral("codepositor"));
	QCoreApplication::setApplicationVersion(QStringLiteral(LMMS_VERSION));

	const QString cmd = QString::fromLocal8Bit(argv[1]);
	QStringList args;
	for (int i = 2; i < argc; ++i)
	{
		args.append(QString::fromLocal8Bit(argv[i]));
	}

	if (cmd == QStringLiteral("-h") || cmd == QStringLiteral("--help") || cmd == QStringLiteral("help"))
	{
		printHelp();
		return EXIT_SUCCESS;
	}
	if (cmd == QStringLiteral("-v") || cmd == QStringLiteral("--version") || cmd == QStringLiteral("version"))
	{
		printVersion(argv[0]);
		return EXIT_SUCCESS;
	}

	if (cmd == QStringLiteral("open")) { return cmdOpen(args); }
	if (cmd == QStringLiteral("init")) { return cmdInit(args); }
	if (cmd == QStringLiteral("import")) { return cmdImport(args); }
	if (cmd == QStringLiteral("import-midi")) { return cmdImportMidi(args); }
	if (cmd == QStringLiteral("validate")) { return cmdValidate(args); }
	if (cmd == QStringLiteral("inspect")) { return cmdInspect(args); }
	if (cmd == QStringLiteral("theory")) { return cmdTheory(args); }
	if (cmd == QStringLiteral("preset")) { return cmdPreset(args); }
	if (cmd == QStringLiteral("list-instruments")) { return cmdListPlugins(QStringLiteral("instrument"), args); }
	if (cmd == QStringLiteral("list-effects")) { return cmdListPlugins(QStringLiteral("effect"), args); }
	if (cmd == QStringLiteral("list-samples")) { return cmdListSamples(args); }
	if (cmd == QStringLiteral("describe-plugin")) { return cmdDescribePlugin(args); }
	if (cmd == QStringLiteral("synth")) { return cmdSynth(args); }
	if (cmd == QStringLiteral("index")) { return cmdIndex(args); }
	if (cmd == QStringLiteral("search-assets")) { return cmdSearchAssets(args); }
	if (cmd == QStringLiteral("render")) { return cmdRender(args); }
	if (cmd == QStringLiteral("analyze")) { return cmdAnalyze(args); }
	if (cmd == QStringLiteral("analyze-ref")) { return cmdAnalyzeRef(args); }
	if (cmd == QStringLiteral("match-assets")) { return cmdMatchAssets(args); }
	if (cmd == QStringLiteral("compare")) { return cmdCompare(args); }

	QTextStream err(stderr);
	err << "Error: unknown command '" << cmd << "'. Run 'codepositor --help' for usage.\n";
	return EXIT_FAILURE;
}

int CodepositorCli::cmdOpen(const QStringList& args)
{
	const QString siblingBinary = QCoreApplication::applicationDirPath() + QStringLiteral("/codepositor-studio");
	const QString program = QFileInfo::exists(siblingBinary) ? siblingBinary : QStringLiteral("codepositor-studio");

	if (!QProcess::startDetached(program, args))
	{
		QTextStream err(stderr);
		err << "Error: failed to launch '" << program << "'.\n";
		return EXIT_FAILURE;
	}
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdInit(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	const QString name = takeOptionValue(args, QStringLiteral("--name"), QStringLiteral("-n"));
	const QString tmpl = takeOptionValue(args, QStringLiteral("--template"), QStringLiteral("-t"));

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor init <dir> [--name <project-name>] [--template <name>]\n";
		return EXIT_FAILURE;
	}

	const QString targetDir = QDir(args.first()).absolutePath();
	QString errorMsg;
	if (!ProjectYamlFormat::scaffoldProject(targetDir, name, tmpl, &errorMsg))
	{
		QTextStream err(stderr);
		err << "Error: " << errorMsg << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["status"] = "ok";
	out["project_dir"] = toStd(targetDir);
	out["manifest"] = toStd(QDir(targetDir).filePath(QString::fromLatin1(ProjectYamlFormat::RootManifestName)));
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdImport(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);

	if (args.size() < 2)
	{
		QTextStream err(stderr);
		err << "Usage: codepositor import <project.mmp|mmpz> <target-dir>\n";
		return EXIT_FAILURE;
	}

	const QString inFile = args[0];
	const QString targetDir = QDir(args[1]).absolutePath();
	QString errorMsg;
	if (!ProjectYamlFormat::importModernLmmsProject(inFile, targetDir, &errorMsg))
	{
		QTextStream err(stderr);
		err << "Error: " << errorMsg << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["status"] = "ok";
	out["source"] = toStd(inFile);
	out["project_dir"] = toStd(targetDir);
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdImportMidi(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	const QString trackSlug = takeOptionValue(args, QStringLiteral("--track"), QStringLiteral("-t"));
	const QString projectPath = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));
	const QString clipNameOpt = takeOptionValue(args, QStringLiteral("--clip"), QStringLiteral("-c"));
	const QString midiTrackStr = takeOptionValue(args, QStringLiteral("--midi-track"));

	if (args.isEmpty() || trackSlug.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor import-midi <file.mid> --track <track-slug> [--project <dir>] [--clip <name>] [--midi-track <n>]\n";
		return EXIT_FAILURE;
	}

	const int filterTrack = midiTrackStr.isEmpty() ? -1 : midiTrackStr.toInt();
	const ImportedMidiFile midi = MusicalNotation::parseMidiFile(args.first(), filterTrack);
	if (!midi.error.isEmpty())
	{
		QTextStream err(stderr);
		err << "Error: " << midi.error << "\n";
		return EXIT_FAILURE;
	}

	const QString root = ProjectYamlFormat::resolveProjectRoot(projectPath);
	const QString clipName = clipNameOpt.isEmpty() ? QFileInfo(args.first()).completeBaseName() : clipNameOpt;
	const QString clipFile = QDir(root).filePath(
		QStringLiteral("tracks/%1/clips/%2.yaml").arg(trackSlug, MusicalNotation::slugify(clipName, QStringLiteral("midi"))));

	QString errorMsg;
	if (!ProjectYamlFormat::writeMidiClipYaml(clipFile, clipName, midi.notes,
		TimeSig(midi.timeSigNum, midi.timeSigDen), &errorMsg))
	{
		QTextStream err(stderr);
		err << "Error: " << errorMsg << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["status"] = "ok";
	out["clip_file"] = toStd(clipFile);
	out["notes_imported"] = static_cast<int>(midi.notes.size());
	out["detected_bpm"] = midi.bpm;
	out["time_signature"] = toStd(QStringLiteral("%1/%2").arg(midi.timeSigNum).arg(midi.timeSigDen));
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdValidate(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	const QString singleFile = takeOptionValue(args, QStringLiteral("--file"), QStringLiteral("-f"));
	const QString projectDir = args.isEmpty() ? QDir::currentPath() : args.first();

	const YamlCompileResult res = singleFile.isEmpty()
		? ProjectYamlFormat::compileProject(projectDir, false)
		: ProjectYamlFormat::compileFile(projectDir, singleFile);

	YAML::Node out(YAML::NodeType::Map);
	out["ok"] = res.ok;
	out["project_root"] = toStd(res.projectRoot);
	if (!singleFile.isEmpty()) { out["file"] = toStd(singleFile); }
	if (!res.diagnostics.empty())
	{
		out["diagnostics"] = diagnosticsToYaml(res.diagnostics);
	}
	writeOut(out, fmt);
	return res.ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

int CodepositorCli::cmdInspect(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	const QString projectDir = args.isEmpty() ? QDir::currentPath() : args.first();

	const ProjectSummary summary = ProjectYamlFormat::inspectProject(projectDir);

	YAML::Node out(YAML::NodeType::Map);
	out["ok"] = summary.ok;
	out["name"] = toStd(summary.name);
	out["project_root"] = toStd(summary.projectRoot);
	out["bpm"] = summary.bpm;
	out["time_signature"] = toStd(QStringLiteral("%1/%2").arg(summary.timeSigNum).arg(summary.timeSigDen));
	if (!summary.keySignature.isEmpty()) { out["key"] = toStd(summary.keySignature); }
	out["master_volume"] = summary.masterVolume;
	out["length_bars"] = summary.lengthBars;

	YAML::Node tracks(YAML::NodeType::Sequence);
	for (const auto& t : summary.tracks)
	{
		YAML::Node tn(YAML::NodeType::Map);
		tn["slug"] = toStd(t.slug);
		tn["name"] = toStd(t.name);
		tn["type"] = toStd(t.type);
		if (!t.instrument.isEmpty()) { tn["instrument"] = toStd(t.instrument); }
		tn["mixer_channel"] = t.mixerChannel;
		if (t.muted) { tn["muted"] = true; }
		if (t.solo) { tn["solo"] = true; }
		tn["clips"] = static_cast<int>(t.clipFiles.size());
		tn["notes"] = t.noteCount;
		tracks.push_back(tn);
	}
	out["tracks"] = tracks;

	YAML::Node mixer(YAML::NodeType::Sequence);
	for (const auto& m : summary.mixerChannels)
	{
		YAML::Node mn(YAML::NodeType::Map);
		mn["index"] = m.index;
		mn["name"] = toStd(m.name);
		mn["volume"] = m.volume;
		if (m.muted) { mn["muted"] = true; }
		if (!m.effects.isEmpty())
		{
			YAML::Node fx(YAML::NodeType::Sequence);
			fx.SetStyle(YAML::EmitterStyle::Flow);
			for (const QString& e : m.effects) { fx.push_back(toStd(e)); }
			mn["effects"] = fx;
		}
		mixer.push_back(mn);
	}
	out["mixer"] = mixer;

	if (!summary.localSamples.isEmpty())
	{
		YAML::Node s(YAML::NodeType::Sequence);
		s.SetStyle(YAML::EmitterStyle::Flow);
		for (const QString& item : summary.localSamples) { s.push_back(toStd(item)); }
		out["local_samples"] = s;
	}
	if (!summary.localPresets.isEmpty())
	{
		YAML::Node p(YAML::NodeType::Sequence);
		p.SetStyle(YAML::EmitterStyle::Flow);
		for (const QString& item : summary.localPresets) { p.push_back(toStd(item)); }
		out["local_presets"] = p;
	}
	if (!summary.diagnostics.empty())
	{
		out["diagnostics"] = diagnosticsToYaml(summary.diagnostics);
	}

	writeOut(out, fmt);
	return summary.ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

int CodepositorCli::cmdTheory(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	const QString octaveOpt = takeOptionValue(args, QStringLiteral("--octave"), QStringLiteral("-o"));
	const QString inversionOpt = takeOptionValue(args, QStringLiteral("--inversion"), QStringLiteral("-i"));

	if (args.size() < 2)
	{
		QTextStream err(stderr);
		err << "Usage:\n"
			<< "  codepositor theory scale \"<root> <scale>\" [--octave 3-5]\n"
			<< "  codepositor theory chord \"<symbol>\" [--octave 4] [--inversion 0]\n";
		return EXIT_FAILURE;
	}

	const QString sub = args[0].toLower();
	const QString expr = args.mid(1).join(QLatin1Char(' '));

	if (sub == QStringLiteral("scale"))
	{
		const auto spec = MusicalNotation::parseScale(expr);
		if (!spec.has_value())
		{
			QTextStream err(stderr);
			err << "Error: unrecognized scale '" << expr << "'.\n";
			return EXIT_FAILURE;
		}
		int minOct = 3;
		int maxOct = 5;
		if (!octaveOpt.isEmpty())
		{
			const QStringList range = octaveOpt.split(QLatin1Char('-'));
			minOct = range[0].toInt();
			maxOct = range.size() > 1 ? range[1].toInt() : minOct;
		}

		const auto notes = MusicalNotation::scaleNotes(*spec, minOct, maxOct);
		const bool preferFlats = spec->rootName.contains(QLatin1Char('b'));

		YAML::Node out(YAML::NodeType::Map);
		out["scale"] = toStd(spec->rootName + QLatin1Char(' ') + spec->scaleName);
		YAML::Node ivNode(YAML::NodeType::Sequence);
		ivNode.SetStyle(YAML::EmitterStyle::Flow);
		for (int iv : spec->intervals) { ivNode.push_back(iv); }
		out["intervals"] = ivNode;

		YAML::Node notesNode(YAML::NodeType::Sequence);
		notesNode.SetStyle(YAML::EmitterStyle::Flow);
		for (int k : notes) { notesNode.push_back(toStd(MusicalNotation::formatNote(k, preferFlats))); }
		out["notes"] = notesNode;
		writeOut(out, fmt);
		return EXIT_SUCCESS;
	}

	if (sub == QStringLiteral("chord"))
	{
		const int octave = octaveOpt.isEmpty() ? 4 : octaveOpt.toInt();
		const int inversion = inversionOpt.isEmpty() ? 0 : inversionOpt.toInt();
		const auto spec = MusicalNotation::parseChord(expr, octave, inversion);
		if (!spec.has_value())
		{
			QTextStream err(stderr);
			err << "Error: unrecognized chord '" << expr << "'.\n";
			return EXIT_FAILURE;
		}
		const bool preferFlats = spec->rootName.contains(QLatin1Char('b'));

		YAML::Node out(YAML::NodeType::Map);
		out["chord"] = toStd(expr);
		out["root"] = toStd(spec->rootName);
		out["quality"] = toStd(spec->chordName);
		YAML::Node ivNode(YAML::NodeType::Sequence);
		ivNode.SetStyle(YAML::EmitterStyle::Flow);
		for (int iv : spec->intervals) { ivNode.push_back(iv); }
		out["intervals"] = ivNode;

		YAML::Node notesNode(YAML::NodeType::Sequence);
		notesNode.SetStyle(YAML::EmitterStyle::Flow);
		for (int k : spec->midiNotes) { notesNode.push_back(toStd(MusicalNotation::formatNote(k, preferFlats))); }
		out["notes"] = notesNode;
		writeOut(out, fmt);
		return EXIT_SUCCESS;
	}

	QTextStream err(stderr);
	err << "Error: unknown theory subcommand '" << sub << "' (expected 'scale' or 'chord').\n";
	return EXIT_FAILURE;
}

int CodepositorCli::cmdPreset(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	const bool installGlobal = takeFlag(args, QStringLiteral("--global"), QStringLiteral("-g"));
	const QString projectDir = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage:\n"
			<< "  codepositor preset save <track-slug> <preset-name> [--project <dir>] [--global]\n"
			<< "  codepositor preset install <file.preset.yaml>\n";
		return EXIT_FAILURE;
	}

	const QString sub = args[0].toLower();
	QString outPath;
	QString errMsg;

	if (sub == QStringLiteral("save"))
	{
		if (args.size() < 3)
		{
			QTextStream err(stderr);
			err << "Usage: codepositor preset save <track-slug> <preset-name> [--project <dir>] [--global]\n";
			return EXIT_FAILURE;
		}
		if (!ProjectYamlFormat::savePresetFromTrack(
			projectDir.isEmpty() ? QDir::currentPath() : projectDir,
			args[1], args[2], installGlobal, &outPath, &errMsg))
		{
			QTextStream err(stderr);
			err << "Error: " << errMsg << "\n";
			return EXIT_FAILURE;
		}
		YAML::Node out(YAML::NodeType::Map);
		out["status"] = "ok";
		out["scope"] = installGlobal ? "global" : "project";
		out["preset_file"] = toStd(outPath);
		writeOut(out, fmt);
		return EXIT_SUCCESS;
	}

	if (sub == QStringLiteral("install"))
	{
		if (args.size() < 2)
		{
			QTextStream err(stderr);
			err << "Usage: codepositor preset install <file.preset.yaml>\n";
			return EXIT_FAILURE;
		}
		if (!ProjectYamlFormat::installPresetGlobally(args[1], &outPath, &errMsg))
		{
			QTextStream err(stderr);
			err << "Error: " << errMsg << "\n";
			return EXIT_FAILURE;
		}
		YAML::Node out(YAML::NodeType::Map);
		out["status"] = "ok";
		out["installed_to"] = toStd(outPath);
		writeOut(out, fmt);
		return EXIT_SUCCESS;
	}

	QTextStream err(stderr);
	err << "Error: unknown preset subcommand '" << sub << "'.\n";
	return EXIT_FAILURE;
}

int CodepositorCli::cmdListPlugins(const QString& kind, const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	ConfigManager::inst()->loadConfigFile();
	PluginFactory::setupSearchPaths();

	const Plugin::Type ptype = (kind == QStringLiteral("effect")) ? Plugin::Type::Effect : Plugin::Type::Instrument;
	const auto descriptors = getPluginFactory()->descriptors(ptype);

	YAML::Node out(YAML::NodeType::Map);
	out["kind"] = toStd(kind);
	YAML::Node list(YAML::NodeType::Sequence);
	for (const Plugin::Descriptor* desc : descriptors)
	{
		if (!desc || !desc->name) { continue; }
		YAML::Node item(YAML::NodeType::Map);
		item["name"] = desc->name;
		if (desc->displayName) { item["display_name"] = desc->displayName; }
		if (desc->description) { item["description"] = desc->description; }
		list.push_back(item);
	}
	out["count"] = static_cast<int>(list.size());
	out["plugins"] = list;
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdListSamples(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	ConfigManager::inst()->loadConfigFile();

	AssetSearchQuery q;
	q.kind = QStringLiteral("sample");
	q.query = takeOptionValue(args, QStringLiteral("--query"), QStringLiteral("-q"));
	q.category = takeOptionValue(args, QStringLiteral("--category"), QStringLiteral("-c"));
	const QString limitStr = takeOptionValue(args, QStringLiteral("--limit"), QStringLiteral("-l"));
	q.limit = limitStr.isEmpty() ? 50 : limitStr.toInt();
	const QString proj = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));

	const auto hits = AssetIndex::searchAssets(q, proj.isEmpty() ? QDir::currentPath() : proj);
	YAML::Node out(YAML::NodeType::Map);
	out["count"] = static_cast<int>(hits.size());
	YAML::Node items(YAML::NodeType::Sequence);
	for (const auto& e : hits) { items.push_back(assetEntryToYaml(e)); }
	out["samples"] = items;
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdDescribePlugin(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor describe-plugin <plugin-name>\n";
		return EXIT_FAILURE;
	}

	const QString pluginName = args.first().trimmed().toLower();
	Engine::init(true);
	PluginFactory::setupSearchPaths();

	const auto info = getPluginFactory()->pluginInfo(pluginName.toUtf8().constData());
	if (info.isNull() || !info.descriptor)
	{
		Engine::destroy();
		QTextStream err(stderr);
		err << "Error: plugin '" << pluginName << "' not found. Use 'list-instruments' or 'list-effects'.\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["name"] = info.descriptor->name;
	if (info.descriptor->displayName) { out["display_name"] = info.descriptor->displayName; }
	if (info.descriptor->description) { out["description"] = info.descriptor->description; }
	out["type"] = (info.descriptor->type == Plugin::Type::Effect ? "effect" : "instrument");

	if (info.descriptor->type == Plugin::Type::Instrument)
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		if (track)
		{
			Instrument* inst = track->loadInstrument(pluginName);
			if (inst)
			{
				// Dump default XML attributes (exact YAML `params:` keys!)
				QDomDocument doc(QStringLiteral("inspect"));
				QDomElement root = doc.createElement(QStringLiteral("root"));
				doc.appendChild(root);
				const QDomElement saved = inst->saveState(doc, root);
				const auto attrs = saved.attributes();
				YAML::Node defaults(YAML::NodeType::Map);
				QStringList attrKeys;
				for (int i = 0; i < attrs.count(); ++i) { attrKeys.append(attrs.item(i).nodeName()); }
				attrKeys.sort();
				for (const QString& k : attrKeys)
				{
					defaults[toStd(k)] = toStd(saved.attribute(k));
				}
				if (defaults.size() > 0) { out["default_params"] = defaults; }

				// Walk AutomatableModel children for real ranges & types
				YAML::Node models(YAML::NodeType::Sequence);
				for (AutomatableModel* m : inst->findChildren<AutomatableModel*>())
				{
					if (!m || m->displayName().isEmpty()) { continue; }
					YAML::Node mn(YAML::NodeType::Map);
					mn["label"] = toStd(m->displayName());
					mn["min"] = m->minValue<float>();
					mn["max"] = m->maxValue<float>();
					mn["step"] = m->step<float>();
					mn["default"] = m->initValue<float>();
					if (auto* cb = dynamic_cast<ComboBoxModel*>(m))
					{
						YAML::Node opts(YAML::NodeType::Sequence);
						opts.SetStyle(YAML::EmitterStyle::Flow);
						for (int idx = 0; idx < cb->size(); ++idx) { opts.push_back(toStd(cb->itemText(idx))); }
						mn["options"] = opts;
					}
					models.push_back(mn);
				}
				if (models.size() > 0) { out["controls"] = models; }
			}
		}
	}

	Engine::destroy();
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdSynth(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);

	ProceduralSynthOptions opts;
	const QString outPath = takeOptionValue(args, QStringLiteral("--output"), QStringLiteral("-o"));
	opts.rightExpression = takeOptionValue(args, QStringLiteral("--expr-r"));
	const QString durStr = takeOptionValue(args, QStringLiteral("--duration"), QStringLiteral("-d"));
	const QString srStr = takeOptionValue(args, QStringLiteral("--samplerate"), QStringLiteral("-s"));
	const QString freqStr = takeOptionValue(args, QStringLiteral("--freq"), QStringLiteral("-f"));
	opts.bytebeatMode = takeFlag(args, QStringLiteral("--bytebeat"));
	if (takeFlag(args, QStringLiteral("--no-normalize"))) { opts.normalize = false; }

	if (!durStr.isEmpty()) { opts.durationSec = durStr.toDouble(); }
	if (!srStr.isEmpty()) { opts.sampleRate = srStr.toInt(); }
	if (!freqStr.isEmpty()) { opts.baseFreqHz = freqStr.toDouble(); }

	if (args.isEmpty() || outPath.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor synth \"<expr>\" -o <out.wav> [--expr-r \"<expr>\"] "
			<< "[--duration 1.0] [--samplerate 44100] [--freq 220] [--bytebeat] [--no-normalize]\n";
		return EXIT_FAILURE;
	}

	opts.expression = args.first();
	const ProceduralSynthResult res = ProceduralSynth::renderToWav(opts, outPath);
	if (!res.ok)
	{
		QTextStream err(stderr);
		err << "Error: " << res.error << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["status"] = "ok";
	out["output"] = toStd(res.outputFile);
	out["frames"] = res.framesRendered;
	out["sample_rate"] = res.sampleRate;
	out["peak"] = round2(res.peakAmplitude);
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdIndex(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	ConfigManager::inst()->loadConfigFile();

	const bool rebuild = takeFlag(args, QStringLiteral("--rebuild"));
	const QString projectDir = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));
	const QString factoryOut = takeOptionValue(args, QStringLiteral("--factory-out"));

	if (!factoryOut.isEmpty())
	{
		const auto factoryAssets = AssetIndex::updateTierIndex(factoryOut, QStringLiteral("factory"),
			{ConfigManager::inst()->factorySamplesDir()},
			{ConfigManager::inst()->factoryPresetsDir()},
			true, true);
		YAML::Node out(YAML::NodeType::Map);
		out["status"] = "ok";
		out["factory_index"] = toStd(factoryOut);
		out["indexed_count"] = static_cast<int>(factoryAssets.size());
		writeOut(out, fmt);
		return EXIT_SUCCESS;
	}

	const QString targetProj = projectDir.isEmpty() ? QDir::currentPath() : projectDir;
	const auto merged = AssetIndex::loadMergedIndex(targetProj, true, true, rebuild);

	int projectCount = 0;
	int userCount = 0;
	int factoryCount = 0;
	for (const auto& e : merged)
	{
		if (e.scope == QStringLiteral("project")) { ++projectCount; }
		else if (e.scope == QStringLiteral("user")) { ++userCount; }
		else { ++factoryCount; }
	}

	YAML::Node out(YAML::NodeType::Map);
	out["status"] = "ok";
	out["total"] = static_cast<int>(merged.size());
	out["project_assets"] = projectCount;
	out["user_assets"] = userCount;
	out["factory_assets"] = factoryCount;
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdSearchAssets(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	ConfigManager::inst()->loadConfigFile();

	AssetSearchQuery q;
	q.query = takeOptionValue(args, QStringLiteral("--query"), QStringLiteral("-q"));
	q.scope = takeOptionValue(args, QStringLiteral("--scope"));
	q.kind = takeOptionValue(args, QStringLiteral("--kind"), QStringLiteral("-k"));
	q.category = takeOptionValue(args, QStringLiteral("--category"), QStringLiteral("-c"));
	q.brightness = takeOptionValue(args, QStringLiteral("--bright"));
	const QString subMinStr = takeOptionValue(args, QStringLiteral("--sub-min"));
	if (!subMinStr.isEmpty()) { q.subMin = subMinStr.toFloat(); }
	const QString decayMaxStr = takeOptionValue(args, QStringLiteral("--decay-max"));
	if (!decayMaxStr.isEmpty()) { q.decayMaxMs = decayMaxStr.toFloat(); }
	if (takeFlag(args, QStringLiteral("--tonal"))) { q.tonalFilter = 1; }
	if (takeFlag(args, QStringLiteral("--noisy"))) { q.tonalFilter = 0; }
	const QString limitStr = takeOptionValue(args, QStringLiteral("--limit"), QStringLiteral("-l"));
	if (!limitStr.isEmpty()) { q.limit = limitStr.toInt(); }
	const QString proj = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));
	if (q.query.isEmpty() && !args.isEmpty()) { q.query = args.first(); }

	const auto hits = AssetIndex::searchAssets(q, proj.isEmpty() ? QDir::currentPath() : proj);

	YAML::Node out(YAML::NodeType::Map);
	out["count"] = static_cast<int>(hits.size());
	YAML::Node items(YAML::NodeType::Sequence);
	for (const auto& e : hits) { items.push_back(assetEntryToYaml(e)); }
	out["assets"] = items;
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdRender(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat outFmt = extractFormat(args);

	const QString outputPath = takeOptionValue(args, QStringLiteral("--output"), QStringLiteral("-o"));
	const QString audioFmtStr = takeOptionValue(args, QStringLiteral("--audio-format"), QStringLiteral("-f"));
	const QString barsSpec = takeOptionValue(args, QStringLiteral("--bars"));
	const QString tracksFilter = takeOptionValue(args, QStringLiteral("--tracks"));
	const QString srStr = takeOptionValue(args, QStringLiteral("--samplerate"), QStringLiteral("-s"));
	const QString brStr = takeOptionValue(args, QStringLiteral("--bitrate"), QStringLiteral("-b"));
	const bool stemsMode = takeFlag(args, QStringLiteral("--stems"));
	const bool floatDepth = takeFlag(args, QStringLiteral("--float"), QStringLiteral("-a"));

	const QString inputPath = args.isEmpty() ? QDir::currentPath() : args.first();
	if (outputPath.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor render [project-dir] -o <out.wav|mp3|flac|ogg|stems-dir> "
			<< "[--bars START-END] [--tracks slug1,slug2] [--stems] [-s 44100] [-b 192] [--float]\n";
		return EXIT_FAILURE;
	}

	const int sampleRate = srStr.isEmpty() ? 44100 : std::clamp(srStr.toInt(), 22050, 192000);
	const int bitrate = brStr.isEmpty() ? 192 : brStr.toInt();
	const auto bitDepth = floatDepth ? OutputSettings::BitDepth::Depth32Bit : OutputSettings::BitDepth::Depth16Bit;
	OutputSettings os(sampleRate, bitrate, bitDepth, OutputSettings::StereoMode::JointStereo);

	QString ext = audioFmtStr.isEmpty() ? (QLatin1Char('.') + QFileInfo(outputPath).suffix().toLower())
		: (audioFmtStr.startsWith(QLatin1Char('.')) ? audioFmtStr.toLower() : (QLatin1Char('.') + audioFmtStr.toLower()));
	if (ext == QStringLiteral(".")) { ext = QStringLiteral(".wav"); }
	const auto exportFmt = ProjectRenderer::getFileFormatFromExtension(ext);

	QString errMsg;
	if (!renderProjectSync(inputPath, outputPath, exportFmt, os, stemsMode, barsSpec, tracksFilter, &errMsg))
	{
		QTextStream err(stderr);
		err << "Error: " << errMsg << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["status"] = "ok";
	out["input"] = toStd(inputPath);
	out["output"] = toStd(outputPath);
	out["mode"] = stemsMode ? "stems" : "mix";
	if (!barsSpec.isEmpty()) { out["bars"] = toStd(barsSpec); }
	if (!tracksFilter.isEmpty()) { out["tracks"] = toStd(tracksFilter); }
	out["sample_rate"] = sampleRate;
	writeOut(out, outFmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdAnalyze(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	const QString fromStr = takeOptionValue(args, QStringLiteral("--from"));
	const QString toStr = takeOptionValue(args, QStringLiteral("--to"));
	const QString bpmStr = takeOptionValue(args, QStringLiteral("--bpm"));
	const double bpm = bpmStr.isEmpty() ? 0.0 : bpmStr.toDouble();

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor analyze <audio-file|project-dir> [--from T] [--to T] [--bpm N]\n";
		return EXIT_FAILURE;
	}

	QTemporaryDir tmpDir;
	QString audioFile = args.first();
	if (ProjectYamlFormat::isProjectPath(audioFile))
	{
		const QString tmpWav = tmpDir.filePath(QStringLiteral("analyze_render.wav"));
		OutputSettings os(44100, 160, OutputSettings::BitDepth::Depth16Bit, OutputSettings::StereoMode::JointStereo);
		QString errMsg;
		if (!renderProjectSync(audioFile, tmpWav, ProjectRenderer::ExportFileFormat::Wave,
			os, false, QString(), QString(), &errMsg))
		{
			QTextStream err(stderr);
			err << "Error: " << errMsg << "\n";
			return EXIT_FAILURE;
		}
		audioFile = tmpWav;
	}

	const double startSec = fromStr.isEmpty() ? 0.0 : MusicalNotation::parseTimeSeconds(fromStr, bpm).value_or(0.0);
	const double endSec = toStr.isEmpty() ? -1.0 : MusicalNotation::parseTimeSeconds(toStr, bpm).value_or(-1.0);

	const AudioAnalysisReport rep = AudioAnalyzer::analyzeFile(audioFile, startSec, endSec);
	if (!rep.ok)
	{
		QTextStream err(stderr);
		err << "Error: " << rep.error << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out = analysisToYaml(rep);
	out["source"] = toStd(args.first());
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdAnalyzeRef(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	const QString roleStr = takeOptionValue(args, QStringLiteral("--role"), QStringLiteral("-r")).toLower();
	const QString fromStr = takeOptionValue(args, QStringLiteral("--from"));
	const QString toStr = takeOptionValue(args, QStringLiteral("--to"));
	const QString bpmStr = takeOptionValue(args, QStringLiteral("--bpm"));
	const double bpm = bpmStr.isEmpty() ? 0.0 : bpmStr.toDouble();

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor analyze-ref <audio-file> [--role auto|melody|bass|drums|chords] [--from T] [--to T] [--bpm N]\n";
		return EXIT_FAILURE;
	}

	ReferenceRole role = ReferenceRole::Auto;
	if (roleStr == QStringLiteral("melody")) { role = ReferenceRole::Melody; }
	else if (roleStr == QStringLiteral("bass")) { role = ReferenceRole::Bass; }
	else if (roleStr == QStringLiteral("drums")) { role = ReferenceRole::Drums; }
	else if (roleStr == QStringLiteral("chords")) { role = ReferenceRole::Chords; }

	const double startSec = fromStr.isEmpty() ? 0.0 : MusicalNotation::parseTimeSeconds(fromStr, bpm).value_or(0.0);
	const double endSec = toStr.isEmpty() ? -1.0 : MusicalNotation::parseTimeSeconds(toStr, bpm).value_or(-1.0);

	const ReferenceAnalysisReport ref = AudioAnalyzer::analyzeReference(args.first(), role, startSec, endSec);
	if (!ref.ok)
	{
		QTextStream err(stderr);
		err << "Error: " << ref.error << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["source"] = toStd(args.first());
	out["estimated_bpm"] = ref.estimatedBpm;
	out["detected_key"] = toStd(ref.detectedKey);
	out["acoustics"] = analysisToYaml(ref.acoustics);

	if (!ref.notes.empty())
	{
		YAML::Node seq(YAML::NodeType::Sequence);
		for (const auto& ev : ref.notes)
		{
			YAML::Node n(YAML::NodeType::Map);
			n.SetStyle(YAML::EmitterStyle::Flow);
			n["start_sec"] = round2(ev.startSec);
			n["dur_sec"] = round2(ev.durationSec);
			n["note"] = toStd(MusicalNotation::formatNote(ev.midiKey));
			n["vel"] = ev.velocity;
			seq.push_back(n);
		}
		out["extracted_notes"] = seq;
	}

	if (!ref.drumHits.empty())
	{
		YAML::Node seq(YAML::NodeType::Sequence);
		for (const auto& hit : ref.drumHits)
		{
			YAML::Node n(YAML::NodeType::Map);
			n.SetStyle(YAML::EmitterStyle::Flow);
			n["t_sec"] = round2(hit.timeSec);
			n["band"] = toStd(hit.band);
			n["vel"] = hit.velocity;
			seq.push_back(n);
		}
		out["drum_hits"] = seq;
	}

	if (!ref.chords.empty())
	{
		YAML::Node seq(YAML::NodeType::Sequence);
		for (const auto& ch : ref.chords)
		{
			YAML::Node n(YAML::NodeType::Map);
			n.SetStyle(YAML::EmitterStyle::Flow);
			n["start_sec"] = round2(ch.startSec);
			n["end_sec"] = round2(ch.endSec);
			n["chord"] = toStd(ch.chord);
			n["confidence"] = round2(ch.confidence);
			seq.push_back(n);
		}
		out["chords"] = seq;
	}

	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdMatchAssets(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	ConfigManager::inst()->loadConfigFile();

	const QString kind = takeOptionValue(args, QStringLiteral("--kind"), QStringLiteral("-k"));
	const QString category = takeOptionValue(args, QStringLiteral("--category"), QStringLiteral("-c"));
	const QString topStr = takeOptionValue(args, QStringLiteral("--top"), QStringLiteral("-n"));
	const QString fromStr = takeOptionValue(args, QStringLiteral("--from"));
	const QString toStr = takeOptionValue(args, QStringLiteral("--to"));
	const QString bpmStr = takeOptionValue(args, QStringLiteral("--bpm"));
	const QString proj = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor match-assets <audio-file> [--kind sample|preset] [--category <cat>] "
			<< "[--from T] [--to T] [--top 10] [--project <dir>]\n";
		return EXIT_FAILURE;
	}

	const double bpm = bpmStr.isEmpty() ? 0.0 : bpmStr.toDouble();
	const double startSec = fromStr.isEmpty() ? 0.0 : MusicalNotation::parseTimeSeconds(fromStr, bpm).value_or(0.0);
	const double endSec = toStr.isEmpty() ? -1.0 : MusicalNotation::parseTimeSeconds(toStr, bpm).value_or(-1.0);
	const int topN = topStr.isEmpty() ? 10 : topStr.toInt();

	QString errMsg;
	const auto matches = AssetIndex::matchAssets(args.first(), kind, category, topN, startSec, endSec,
		proj.isEmpty() ? QDir::currentPath() : proj, &errMsg);
	if (!errMsg.isEmpty())
	{
		QTextStream err(stderr);
		err << "Error: " << errMsg << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["reference"] = toStd(args.first());
	out["count"] = static_cast<int>(matches.size());
	YAML::Node list(YAML::NodeType::Sequence);
	for (const auto& m : matches)
	{
		YAML::Node item = assetEntryToYaml(m.asset);
		item["similarity"] = round2(m.similarity);
		list.push_back(item);
	}
	out["matches"] = list;
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdCompare(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	const OutputFormat fmt = extractFormat(args);
	const QString fromStr = takeOptionValue(args, QStringLiteral("--from"));
	const QString toStr = takeOptionValue(args, QStringLiteral("--to"));
	const QString refFromStr = takeOptionValue(args, QStringLiteral("--ref-from"));
	const QString refToStr = takeOptionValue(args, QStringLiteral("--ref-to"));
	const QString bpmStr = takeOptionValue(args, QStringLiteral("--bpm"));
	const double bpm = bpmStr.isEmpty() ? 0.0 : bpmStr.toDouble();

	if (args.size() < 2)
	{
		QTextStream err(stderr);
		err << "Usage: codepositor compare <candidate.wav> <reference.wav> "
			<< "[--from T] [--to T] [--ref-from T] [--ref-to T] [--bpm N]\n";
		return EXIT_FAILURE;
	}

	const double cStart = fromStr.isEmpty() ? 0.0 : MusicalNotation::parseTimeSeconds(fromStr, bpm).value_or(0.0);
	const double cEnd = toStr.isEmpty() ? -1.0 : MusicalNotation::parseTimeSeconds(toStr, bpm).value_or(-1.0);
	const double rStart = refFromStr.isEmpty() ? cStart
		: MusicalNotation::parseTimeSeconds(refFromStr, bpm).value_or(0.0);
	const double rEnd = refToStr.isEmpty() ? cEnd
		: MusicalNotation::parseTimeSeconds(refToStr, bpm).value_or(-1.0);

	const AudioComparisonReport cmp = AudioAnalyzer::compareFiles(args[0], args[1], cStart, cEnd, rStart, rEnd);
	if (!cmp.ok)
	{
		QTextStream err(stderr);
		err << "Error: " << cmp.error << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["candidate"] = toStd(args[0]);
	out["reference"] = toStd(args[1]);
	out["similarity"] = round2(cmp.similarity);
	YAML::Node delta(YAML::NodeType::Map);
	delta["loudness_diff_db"] = round2(cmp.loudnessDiffDb);
	delta["eq_diff_db"] = eqBandsToYaml(cmp.eqDiffDb);
	delta["stereo_width_diff"] = round2(cmp.stereoWidthDiff);
	delta["tail_decay_diff_ms"] = round2(cmp.tailDecayDiffMs);
	delta["crest_factor_diff_db"] = round2(cmp.crestFactorDiffDb);
	delta["brightness_diff_hz"] = round2(cmp.brightnessDiffHz);
	out["delta"] = delta;

	if (!cmp.hints.isEmpty())
	{
		YAML::Node hints(YAML::NodeType::Sequence);
		for (const QString& h : cmp.hints) { hints.push_back(toStd(h)); }
		out["hints"] = hints;
	}
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

} // namespace lmms
