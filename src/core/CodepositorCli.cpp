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
#include <map>
#include <set>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QEventLoop>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>

#include <sndfile.h>
#include <yaml-cpp/yaml.h>

#include "AssetIndex.h"
#include "AudioAnalyzer.h"
#include "AutomatableModel.h"
#include "ComboBoxModel.h"
#include "ConfigManager.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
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

bool g_cliVerbose = false;

void cliQtMessageHandler(QtMsgType type, const QMessageLogContext& /*ctx*/, const QString& msg)
{
	if (type == QtFatalMsg)
	{
		const QByteArray b = msg.toUtf8();
		std::fprintf(stderr, "Fatal: %s\n", b.constData());
		std::fflush(stderr);
		std::abort();
	}
	if (type == QtCriticalMsg || g_cliVerbose)
	{
		const QByteArray b = msg.toUtf8();
		std::fprintf(stderr, "%s\n", b.constData());
		std::fflush(stderr);
	}
}

std::string toStd(const QString& s)
{
	const QByteArray b = s.toUtf8();
	return std::string(b.constData(), static_cast<std::size_t>(b.size()));
}

YAML::Node roundN(double v, int decimals)
{
	if (!std::isfinite(v)) { return YAML::Node(0); }
	const double scale = std::pow(10.0, decimals);
	double r = std::round(v * scale) / scale;
	if (r == 0.0) { r = 0.0; }
	QString s = QString::number(r, 'f', decimals);
	if (s.contains(QLatin1Char('.')))
	{
		while (s.endsWith(QLatin1Char('0'))) { s.chop(1); }
		if (s.endsWith(QLatin1Char('.'))) { s.chop(1); }
	}
	if (s == QStringLiteral("-0")) { s = QStringLiteral("0"); }
	return YAML::Load(toStd(s));
}

YAML::Node round2(double v)
{
	return roundN(v, 2);
}

YAML::Node round4(double v)
{
	return roundN(v, 4);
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

bool wantHelp(QStringList& args)
{
	return takeFlag(args, QStringLiteral("--help"), QStringLiteral("-h"));
}

struct OptionSpec
{
	const char* longOpt;
	const char* shortOpt;
	const char* argName; // nullptr or "" if boolean flag
	const char* description;
};

struct CommandSpec
{
	const char* name;
	const char* group;
	const char* synopsis;
	const char* summary;
	std::vector<OptionSpec> options;
	int maxPositional = -1; // -1 = unlimited
	const char* extraNotes = nullptr;
};

int levenshteinDistance(const QString& a, const QString& b)
{
	const QString s = a.toLower();
	const QString t = b.toLower();
	const int m = s.size();
	const int n = t.size();
	if (m == 0) { return n; }
	if (n == 0) { return m; }
	std::vector<int> prev(static_cast<std::size_t>(n + 1));
	std::vector<int> curr(static_cast<std::size_t>(n + 1));
	for (int j = 0; j <= n; ++j) { prev[static_cast<std::size_t>(j)] = j; }
	for (int i = 1; i <= m; ++i)
	{
		curr[0] = i;
		for (int j = 1; j <= n; ++j)
		{
			const int cost = (s[i - 1] == t[j - 1]) ? 0 : 1;
			curr[static_cast<std::size_t>(j)] = std::min({
				prev[static_cast<std::size_t>(j)] + 1,
				curr[static_cast<std::size_t>(j - 1)] + 1,
				prev[static_cast<std::size_t>(j - 1)] + cost
			});
		}
		std::swap(prev, curr);
	}
	return prev[static_cast<std::size_t>(n)];
}

QString findClosestString(const QString& input, const std::set<QString>& candidates)
{
	const QString low = input.toLower();
	if (low.isEmpty() || candidates.empty()) { return QString(); }

	// 1. Exact case-insensitive match
	for (const QString& c : candidates)
	{
		if (c.toLower() == low) { return c; }
	}

	// 2. Prefix match (prefer shortest candidate starting with input, if input len >= 2)
	if (low.size() >= 2)
	{
		QString bestPrefix;
		for (const QString& c : candidates)
		{
			if (c.toLower().startsWith(low))
			{
				if (bestPrefix.isEmpty() || c.size() < bestPrefix.size()) { bestPrefix = c; }
			}
		}
		if (!bestPrefix.isEmpty()) { return bestPrefix; }
	}

	// 3. Levenshtein distance threshold
	const int maxDist = std::max(2, static_cast<int>(low.size()) / 3 + 1);
	int bestDist = maxDist + 1;
	QString best;
	for (const QString& c : candidates)
	{
		const int d = levenshteinDistance(low, c);
		if (d < bestDist)
		{
			bestDist = d;
			best = c;
		}
	}
	return (bestDist <= maxDist) ? best : QString();
}

const std::vector<CommandSpec>& commandRegistry()
{
	static const std::vector<CommandSpec> registry = {
		// === Project Commands ===
		{"init", "Project Commands",
			"codepositor init <dir> [--name <name>] [--template <name>]",
			"Create a new YAML project directory",
			{
				{"--name", "-n", "<name>", "Project display name"},
				{"--template", "-t", "<name>", "Project template (basic, electronic, hiphop, acoustic)"}
			}, 1, nullptr},
		{"open", "Project Commands",
			"codepositor open [project-dir|project.yaml]",
			"Launch codepositor-studio GUI on a project",
			{}, -1, nullptr},
		{"import", "Project Commands",
			"codepositor import <project.mmp|mmpz> <target-dir>",
			"Import a modern LMMS (1.2+) project into YAML",
			{}, 2, nullptr},
		{"import-midi", "Project Commands",
			"codepositor import-midi <file.mid> --track <slug> [options...]",
			"Import a Standard MIDI File into a YAML track clip",
			{
				{"--track", "-t", "<slug>", "Target track folder slug (required)"},
				{"--project", "-p", "<dir>", "Project directory (default: cwd)"},
				{"--clip", "-c", "<name>", "Output clip name"},
				{"--midi-track", "", "<n>", "Select a specific 0-based MIDI track index"}
			}, 1, nullptr},
		{"validate", "Project Commands",
			"codepositor validate [dir] [--file <path>] [--strict]",
			"Validate YAML project, params, eldata, samples & mixer routing",
			{
				{"--file", "-f", "<path>", "Validate a single YAML file within the project"},
				{"--strict", "", "", "Verify installed plugins, param keys, eldata, presets & mixer routing"}
			}, 1, nullptr},
		{"inspect", "Project Commands",
			"codepositor inspect [dir]",
			"Print compact project overview (BPM, tracks, mixer, assets)",
			{}, 1, nullptr},
		{"schema", "Project Commands",
			"codepositor schema [project|track|clip|mixer|fx|preset]",
			"Print concise YAML reference for Codepositor project files",
			{}, 1, nullptr},

		// === Assets, Theory & Sound Design ===
		{"index", "Assets, Theory & Sound Design",
			"codepositor index [--rebuild] [--project <dir>] [--factory-out <yaml>]",
			"Build or refresh acoustic asset indexes (project/user/factory)",
			{
				{"--rebuild", "", "", "Force full re-index"},
				{"--project", "-p", "<dir>", "Project directory (default: cwd)"},
				{"--factory-out", "", "<yaml>", "Write precomputed factory index to path"}
			}, 0, nullptr},
		{"search-assets", "Assets, Theory & Sound Design",
			"codepositor search-assets [query] [options...]",
			"Search merged 3-tier asset index (project > user > factory)",
			{
				{"--query", "-q", "<text>", "Keyword search across name, path, and tags"},
				{"--scope", "", "<project|user|factory>", "Restrict search tier"},
				{"--kind", "-k", "<sample|preset>", "Filter asset kind"},
				{"--category", "-c", "<cat>", "Filter folder category (e.g. drums, basses)"},
				{"--bright", "", "<dark|warm|bright>", "Spectral brightness filter"},
				{"--sub-min", "", "<0..1>", "Minimum sub+bass energy ratio"},
				{"--decay-max", "", "<ms>", "Maximum decay duration in ms"},
				{"--tonal", "", "", "Filter tonal/harmonic assets"},
				{"--noisy", "", "", "Filter noisy/percussive assets"},
				{"--include-unavailable", "", "", "Include presets for plugins not compiled in this build"},
				{"--limit", "-l", "<n>", "Maximum results (default: 25)"},
				{"--project", "-p", "<dir>", "Project directory (default: cwd)"}
			}, 1, nullptr},
		{"list-instruments", "Assets, Theory & Sound Design",
			"codepositor list-instruments [options...]",
			"List installed instrument plugins (native + optional LV2/LADSPA)",
			{
				{"--include-lv2", "", "", "Include installed LV2 sub-plugin instruments"},
				{"--include-ladspa", "", "", "Include installed LADSPA sub-plugins (if any)"},
				{"--all", "", "", "Include native + LV2 + LADSPA sub-plugins"},
				{"--query", "-q", "<text>", "Substring filter across plugin name/selector"}
			}, 0, nullptr},
		{"list-effects", "Assets, Theory & Sound Design",
			"codepositor list-effects [options...]",
			"List installed audio effect plugins (native + optional LV2/LADSPA)",
			{
				{"--include-lv2", "", "", "Include installed LV2 sub-plugin effects"},
				{"--include-ladspa", "", "", "Include installed LADSPA sub-plugin effects"},
				{"--all", "", "", "Include native + LV2 + LADSPA sub-plugins"},
				{"--query", "-q", "<text>", "Substring filter across plugin name/selector"}
			}, 0, nullptr},
		{"list-samples", "Assets, Theory & Sound Design",
			"codepositor list-samples [options...]",
			"List available audio samples",
			{
				{"--query", "-q", "<text>", "Substring search filter"},
				{"--category", "-c", "<cat>", "Filter folder category"},
				{"--limit", "-l", "<n>", "Maximum results (default: 50)"},
				{"--project", "-p", "<dir>", "Project directory (default: cwd)"}
			}, 0, nullptr},
		{"list-targets", "Assets, Theory & Sound Design",
			"codepositor list-targets [dir] [filter]",
			"List canonical automatable semantic target paths with ranges & values",
			{}, 2, nullptr},
		{"describe-plugin", "Assets, Theory & Sound Design",
			"codepositor describe-plugin <name|lv2:URI|ladspa:PLUGIN> [name2 ...] [options...]",
			"Inspect native, LV2 or LADSPA plugin params, controls & YAML snippet",
			{
				{"--full", "", "", "Expand large base64/binary default parameters"},
				{"--yaml-snippet", "", "", "Print ready-to-paste YAML block for track.yaml or fx_chain"},
				{"--minimal", "", "", "With --yaml-snippet, limit to top 16 prioritized controls"},
				{"--all", "", "", "With --yaml-snippet, include tempo-sync bookkeeping keys"}
			}, -1, nullptr},
		{"theory", "Assets, Theory & Sound Design",
			"codepositor theory <scale|chord|progression> \"<expr>\" [options...]",
			"Compute scales, jazz/altered chords & voice-led progressions",
			{
				{"--octave", "-o", "<N|N-M>", "Octave or octave range (e.g. 3-5 or 4)"},
				{"--inversion", "-i", "<N>", "Chord inversion index (0 = root position)"},
				{"--range", "-r", "<LOW-HIGH>", "Voice-leading range (default: C3-G4)"},
				{"--voice-lead", "", "", "Enable smooth voice-leading (default for progression)"},
				{"--no-voice-lead", "", "", "Disable voice-leading and return root-position chords"}
			}, -1, nullptr},
		{"groove", "Assets, Theory & Sound Design",
			"codepositor groove <clip.yaml> [options...]",
			"Apply swing and deterministic timing/velocity humanization to a MIDI clip",
			{
				{"--swing", "", "<0.50..0.75>", "Swing ratio (default: 0.50)"},
				{"--grid", "", "<dur>", "Swing subdivision grid (default: 1/8)"},
				{"--humanize-timing", "", "<ms>", "Deterministic timing jitter (+/- ms)"},
				{"--humanize-vel", "", "<n>", "Deterministic velocity jitter (+/- vel)"},
				{"--bpm", "", "<N>", "Tempo for ms->ticks conversion (auto-detected from project.yaml)"},
				{"--seed", "", "<N>", "PRNG seed (default: 42)"}
			}, 1, nullptr},
		{"pattern", "Assets, Theory & Sound Design",
			"codepositor pattern <genre>/<name>|list [options...]",
			"Generate GUI-compatible MIDI clip YAML for genre-classified patterns",
			{
				{"--genre", "", "<genre>", "Filter `pattern list` by genre (general, electronic, hiphop)"},
				{"--role", "", "<role>", "Filter `pattern list` by role (drums, bass, harmony, melody)"},
				{"--chords", "", "\"<C1 C2 ...>\"", "Space-separated chords (voice-led automatically)"},
				{"--note", "", "<pitch>", "Note for drum/pedal patterns (default: C4 drums, C2/C1 bass)"},
				{"--bars", "", "<N>", "Total length in bars (default: chord count or 4)"},
				{"--bars-per-chord", "", "<N>", "Bars per chord (default: evenly spread)"},
				{"--rate", "", "<dur>", "Step duration (e.g. 1/16, 1/8, 1/4, 1b)"},
				{"--direction", "-d", "<dir>", "Arp order: up | down | updown | random"},
				{"--octave", "", "<N>", "Base octave (default: 1-2 bass, 4 arp/chords)"},
				{"--range", "", "<LOW-HIGH>", "Voice-leading range (default: C3-G4)"},
				{"--vel", "", "<1..200>", "Base velocity (default: 95)"},
				{"--accent", "", "<1..200>", "Accent velocity (default: vel + 15; chords uses vel unless set)"},
				{"--gate", "", "<0.1..1.0>", "Note gate ratio of step (default: 0.85)"},
				{"--swing", "", "<0.5..0.75>", "Optional baked swing ratio (default: 0.50; 0.58 for boom-bap)"},
				{"--strum", "", "<ticks>", "Chord strum offset in ticks per voice for general/chords (+/-)"},
				{"--glide", "", "", "Enable pitch-bend glides on phrase endings for hiphop/808-bass"},
				{"--glide-semitones", "", "<N>", "Glide target semitones for hiphop/808-bass (default: +12)"},
				{"--target", "", "<path>", "Semantic automation target for electronic/sidechain-pump (e.g. mixer/02_bass/volume)"},
				{"--depth", "", "<0..1>", "Ducking depth ratio for electronic/sidechain-pump (default: 0.45)"},
				{"--recovery", "", "<0.1..1.0>", "Recovery fraction of step for electronic/sidechain-pump (default: 0.75)"},
				{"--base", "", "<val>", "Resting automation value for electronic/sidechain-pump (default: 1.0)"},
				{"--progression", "", "<cubic|linear>", "Automation curve mode for electronic/sidechain-pump (default: cubic)"},
				{"--drop-gap", "", "", "Mute final beat before drop in electronic/buildup-roll"},
				{"--position", "", "<pos>", "Clip start position (default: \"1:1\")"},
				{"--name", "", "<title>", "Clip name"},
				{"--seed", "", "<N>", "PRNG seed for random/trap-hats rolls (default: 42)"},
				{"--output", "-o", "<file>", "Write clip YAML to file (stdout if omitted)"}
			}, 1,
			"Catalog (run `codepositor pattern list` for structured YAML):\n"
			"  general/chords, general/arp, general/backbeat, general/hats-16th\n"
			"  electronic/four-on-the-floor, electronic/rolling-bass, electronic/offbeat-hats,\n"
			"  electronic/buildup-roll, electronic/sidechain-pump\n"
			"  hiphop/boom-bap-kick, hiphop/trap-hats, hiphop/808-bass\n"
			"  phonk/cowbell-groove"},
		{"preset", "Assets, Theory & Sound Design",
			"codepositor preset <save|install> ... [options...]",
			"Save track patches as reusable .preset.yaml (overwrites existing) or install globally",
			{
				{"--project", "-p", "<dir>", "Project directory (default: cwd)"},
				{"--global", "-g", "", "Save directly to global user preset library"},
				{"--overwrite", "-f", "", "Overwrite existing preset file (default behavior; accepted for clarity)"}
			}, 3,
			"Subcommands:\n  preset save <track-slug> <preset-name> [--project <dir>] [--global] [--overwrite]\n  preset install <file.preset.yaml>"},
		{"synth", "Assets, Theory & Sound Design",
			"codepositor synth \"<expr>\" -o <out.wav> [options...]",
			"Render mathematical / floatbeat / bytebeat expression to stereo WAV",
			{
				{"--output", "-o", "<out.wav>", "Output WAV file path (required)"},
				{"--expr-r", "", "\"<expr>\"", "Independent right-channel expression"},
				{"--duration", "-d", "<sec>", "Duration in seconds (default: 1.0)"},
				{"--samplerate", "-s", "<hz>", "Sample rate (default: 44100)"},
				{"--freq", "-f", "<hz>", "Base frequency variable 'f' (default: 220)"},
				{"--lowpass", "", "<hz>", "Post-process 2-pole Butterworth low-pass filter"},
				{"--highpass", "", "<hz>", "Post-process 2-pole Butterworth high-pass filter"},
				{"--fade-in", "", "<sec>", "Cosine fade-in duration"},
				{"--fade-out", "", "<sec>", "Cosine fade-out duration"},
				{"--fade-loop", "", "<sec>", "Seamless crossfade loop overlap duration"},
				{"--bytebeat", "", "", "Wrap integer output 0..255 -> -1..+1"},
				{"--no-normalize", "", "", "Keep raw amplitude (clamped to [-1, 1])"}
			}, 1,
			"Built-ins: t, i, sr, dur, f, pi, tau, sin, cos, tanh, exp, abs, clamp, sinew, saww,\n"
			"           squarew, trianglew, env(att,dec), noise(), pink(), lp(x,hz,q), hp(x,hz,q), bp(x,hz,q)"},

		// === Build & Audio Verification ===
		{"render", "Build & Audio Verification",
			"codepositor render [dir] -o <out> [options...]",
			"Export full mix, partial bar slices, or parallel uniform-length stems",
			{
				{"--output", "-o", "<path>", "Output file (or directory when --stems is set)"},
				{"--bars", "", "<START-END>", "1-based inclusive bar slice (e.g. 5-8)"},
				{"--preroll", "", "<bars>", "Preroll bars before --bars start (e.g. 1b), trimmed from WAV"},
				{"--tracks", "", "<slug1,slug2>", "Render only matching track slugs/names (preserves automations)"},
				{"--stems", "", "", "Export one file per track named <slug>.<ext>"},
				{"--uniform-length", "", "", "Align all stems to full project length (default with --stems)"},
				{"--no-uniform-length", "", "", "Stop each stem after its own last clip"},
				{"--bypass-master-fx", "", "", "Bypass Master channel FX chain when rendering tracks/stems"},
				{"--jobs", "-j", "<n>", "Parallel worker processes for --stems (default: auto; 1 = sequential)"},
				{"--audio-format", "-f", "<ext>", "Override audio format (wav, flac, ogg, mp3)"},
				{"--samplerate", "-s", "<hz>", "Sample rate (default: 44100)"},
				{"--bitrate", "-b", "<kbps>", "Bitrate for compressed formats (default: 192)"},
				{"--float", "-a", "", "32-bit float WAV depth"}
			}, 1, nullptr},
		{"mix-report", "Build & Audio Verification",
			"codepositor mix-report [dir] [options...]",
			"Render & analyze master + every track stem in parallel in one call",
			{
				{"--bars", "", "<START-END>", "1-based inclusive bar slice (e.g. 5-8)"},
				{"--preroll", "", "<bars>", "Preroll bars before --bars start (e.g. 1b)"},
				{"--jobs", "-j", "<n>", "Parallel worker processes (default: auto; 1 = sequential)"},
				{"--post-master-stems", "", "", "Include Master FX chain when measuring individual track stems (default: pre-master)"},
				{"--check-profile", "", "<profile>", "Check mix against genre targets (lofi-rap, synthwave, edm, acoustic, pop, phonk, trap, dnb, house)"}
			}, 1, nullptr},
		{"analyze", "Build & Audio Verification",
			"codepositor analyze <audio|dir> [options...]",
			"Analyze loudness, 7-band EQ, stereo image, dynamics & section arc",
			{
				{"--from", "", "<T>", "Start time (seconds, MM:SS, or bar:beat with --bpm)"},
				{"--to", "", "<T>", "End time"},
				{"--bpm", "", "<N>", "Tempo for bar-based ranges (auto-detected if project.yaml is present)"},
				{"--sections", "", "<R1,R2,...>", "Comma-separated start-end ranges (e.g. 0-9.4,9.4-28.2)"},
				{"--bars-grid", "", "<dur>", "Slice entire audio into equal bar windows (e.g. 4b)"},
				{"--check-profile", "", "<profile>", "Check audio against genre targets (lofi-rap, synthwave, edm, acoustic, pop, phonk, trap, dnb, house)"}
			}, 1, nullptr},
		{"analyze-ref", "Build & Audio Verification",
			"codepositor analyze-ref <audio> [options...]",
			"Extract BPM, key, rhythm hits, melody/chords & FX profile from reference audio",
			{
				{"--role", "-r", "<role>", "Focus role: auto | melody | bass | drums | chords"},
				{"--from", "", "<T>", "Start time"},
				{"--to", "", "<T>", "End time"},
				{"--bpm", "", "<N>", "Optional BPM override"},
				{"--summary", "", "", "Compact summary only (omit raw per-hit/per-note event lists)"},
				{"--max-events", "", "<n>", "Cap extracted_notes / drum_hits output (default: 64)"},
				{"--full", "", "", "Emit all extracted events without truncation"}
			}, 1, nullptr},
		{"match-assets", "Build & Audio Verification",
			"codepositor match-assets <audio> [options...]",
			"Find closest presets/samples in the 3-tier index by timbre similarity",
			{
				{"--kind", "-k", "<sample|preset>", "Filter asset kind"},
				{"--category", "-c", "<cat>", "Filter folder category"},
				{"--top", "-n", "<N>", "Number of top matches to return (default: 10)"},
				{"--limit", "-l", "<N>", "Alias for --top"},
				{"--from", "", "<T>", "Start time in reference audio"},
				{"--to", "", "<T>", "End time in reference audio"},
				{"--bpm", "", "<N>", "Tempo for bar:beat time ranges"},
				{"--project", "-p", "<dir>", "Project directory (default: cwd)"}
			}, 1, nullptr},
		{"compare", "Build & Audio Verification",
			"codepositor compare <candidate.wav> <reference.wav> [options...]",
			"Diff loudness, 7-band EQ, stereo, reverb tail & dynamics (candidate - reference)",
			{
				{"--from", "", "<T>", "Candidate start time"},
				{"--to", "", "<T>", "Candidate end time"},
				{"--ref-from", "", "<T>", "Reference start time (defaults to --from)"},
				{"--ref-to", "", "<T>", "Reference end time (defaults to --to)"},
				{"--bpm", "", "<N>", "Tempo for bar:beat time ranges"}
			}, 2, nullptr}
	};
	return registry;
}

const CommandSpec* findCommandSpec(const QString& cmdName)
{
	const QString low = cmdName.trimmed().toLower();
	for (const auto& spec : commandRegistry())
	{
		if (low == QLatin1String(spec.name)) { return &spec; }
	}
	return nullptr;
}

QString formatOptionLabel(const OptionSpec& opt)
{
	QString lbl;
	if (opt.shortOpt && opt.shortOpt[0] != '\0')
	{
		lbl = QStringLiteral("%1, %2").arg(QLatin1String(opt.shortOpt), QLatin1String(opt.longOpt));
	}
	else
	{
		lbl = QLatin1String(opt.longOpt);
	}
	if (opt.argName && opt.argName[0] != '\0')
	{
		lbl += QLatin1Char(' ') + QLatin1String(opt.argName);
	}
	return lbl;
}

QString renderCommandSpecHelp(const CommandSpec& spec)
{
	QString out;
	QTextStream ts(&out);
	ts << "Usage: " << spec.synopsis << "\n";
	if (spec.summary && spec.summary[0] != '\0')
	{
		ts << spec.summary << "\n";
	}
	if (!spec.options.empty())
	{
		ts << "\nOptions:\n";
		int pad = 22;
		for (const auto& opt : spec.options)
		{
			pad = std::max(pad, static_cast<int>(formatOptionLabel(opt).size()) + 2);
		}
		for (const auto& opt : spec.options)
		{
			const QString lbl = formatOptionLabel(opt);
			ts << "  " << lbl << QString(std::max(2, pad - static_cast<int>(lbl.size())), QLatin1Char(' '))
			   << opt.description << "\n";
		}
	}
	if (spec.extraNotes && spec.extraNotes[0] != '\0')
	{
		ts << "\n" << spec.extraNotes << "\n";
	}
	return out;
}

bool printCommandHelp(const QString& cmdName)
{
	const QString txt = CodepositorCli::formatCommandHelp(cmdName);
	if (txt.isEmpty()) { return false; }
	QTextStream out(stdout);
	out << txt;
	return true;
}

void normalizeEqualsFlags(QStringList& args)
{
	QStringList out;
	out.reserve(args.size());
	bool pastDoubleDash = false;
	for (const QString& tok : args)
	{
		if (!pastDoubleDash && tok == QStringLiteral("--"))
		{
			pastDoubleDash = true;
			out.append(tok);
			continue;
		}
		if (!pastDoubleDash && tok.startsWith(QStringLiteral("--")))
		{
			const int eq = tok.indexOf(QLatin1Char('='));
			if (eq > 2)
			{
				out.append(tok.left(eq));
				out.append(tok.mid(eq + 1));
				continue;
			}
		}
		out.append(tok);
	}
	args = out;
}

bool isNumericLiteral(const QString& tok)
{
	bool ok = false;
	tok.toDouble(&ok);
	return ok;
}

bool validateCliArgs(const QStringList& args, const QString& cmdName)
{
	const CommandSpec* spec = findCommandSpec(cmdName);
	std::set<QString> knownOpts = {
		QStringLiteral("--format"), QStringLiteral("--json"),
		QStringLiteral("--verbose"), QStringLiteral("--help"), QStringLiteral("-h")
	};
	std::set<QString> valueOpts = {QStringLiteral("--format")};
	if (spec)
	{
		for (const auto& opt : spec->options)
		{
			if (opt.longOpt && opt.longOpt[0] != '\0')
			{
				knownOpts.insert(QLatin1String(opt.longOpt));
				if (opt.argName && opt.argName[0] != '\0') { valueOpts.insert(QLatin1String(opt.longOpt)); }
			}
			if (opt.shortOpt && opt.shortOpt[0] != '\0')
			{
				knownOpts.insert(QLatin1String(opt.shortOpt));
				if (opt.argName && opt.argName[0] != '\0') { valueOpts.insert(QLatin1String(opt.shortOpt)); }
			}
		}
	}

	QStringList errors;
	QStringList positionals;
	for (const QString& tok : args)
	{
		if (tok.startsWith(QLatin1Char('-')) && tok.size() > 1 && !isNumericLiteral(tok))
		{
			if (valueOpts.count(tok) > 0)
			{
				errors.append(QStringLiteral("Error: option '%1' for '%2' requires a value.")
					.arg(tok, cmdName));
			}
			else
			{
				const QString hint = findClosestString(tok, knownOpts);
				QString msg = QStringLiteral("Error: unknown option '%1' for '%2'").arg(tok, cmdName);
				if (!hint.isEmpty()) { msg += QStringLiteral(" (did you mean '%1'?)").arg(hint); }
				msg += QStringLiteral(". Run 'codepositor %1 --help' for valid options.").arg(cmdName);
				errors.append(msg);
			}
		}
		else
		{
			positionals.append(tok);
		}
	}

	if (spec && spec->maxPositional >= 0 && positionals.size() > spec->maxPositional)
	{
		const QStringList extras = positionals.mid(spec->maxPositional);
		errors.append(QStringLiteral("Error: unexpected extra argument(s) for '%1': %2. Run 'codepositor %1 --help' for usage.")
			.arg(cmdName, extras.join(QStringLiteral(", "))));
	}

	if (!errors.isEmpty())
	{
		QTextStream err(stderr);
		for (const QString& e : errors) { err << e << "\n"; }
		return false;
	}
	return true;
}

bool rejectUnknownFlags(const QStringList& args, const QString& cmdName)
{
	return validateCliArgs(args, cmdName);
}

//! Walk up parent directories from a file/dir to read project.yaml's `bpm:` if present
double detectProjectBpmFromPath(const QString& path, double fallbackBpm = 120.0)
{
	QFileInfo fi(path);
	QDir dir = fi.isDir() ? QDir(fi.absoluteFilePath()) : fi.absoluteDir();
	for (int depth = 0; depth < 6; ++depth)
	{
		const QString manifest = dir.filePath(QString::fromLatin1(ProjectYamlFormat::RootManifestName));
		if (QFileInfo::exists(manifest))
		{
			try
			{
				const YAML::Node root = YAML::LoadFile(toStd(manifest));
				if (root && root.IsMap() && root["bpm"])
				{
					const double b = root["bpm"].as<double>(fallbackBpm);
					if (b >= 10.0 && b <= 999.0) { return b; }
				}
			}
			catch (...) {}
			break;
		}
		if (!dir.cdUp()) { break; }
	}
	return fallbackBpm;
}

bool isSecondarySyncParam(const QString& key)
{
	return key.endsWith(QStringLiteral("_numerator"))
		|| key.endsWith(QStringLiteral("_denominator"))
		|| key.endsWith(QStringLiteral("_syncmode"))
		|| key == QStringLiteral("AnalyseIn")
		|| key == QStringLiteral("AnalyseOut")
		|| key == QStringLiteral("userwavefile0")
		|| key == QStringLiteral("userwavefile1")
		|| key == QStringLiteral("userwavefile2");
}

int snippetParamPriority(const QString& key)
{
	const QString k = key.toLower();
	if (k == QStringLiteral("src") || k == QStringLiteral("o1") || k == QStringLiteral("o2")
		|| k.startsWith(QStringLiteral("wavetype")) || k.startsWith(QStringLiteral("vol"))
		|| k == QStringLiteral("threshold") || k == QStringLiteral("ratio")
		|| k == QStringLiteral("attack") || k == QStringLiteral("release")
		|| k == QStringLiteral("knee") || k == QStringLiteral("outgain") || k == QStringLiteral("mix")
		|| k == QStringLiteral("size") || k == QStringLiteral("color")
		|| k == QStringLiteral("delaytimesamples") || k == QStringLiteral("feebackamount")
		|| k == QStringLiteral("width") || k == QStringLiteral("freq") || k == QStringLiteral("gain"))
	{
		return 0;
	}
	if (k.startsWith(QStringLiteral("hp")) || k.startsWith(QStringLiteral("lp"))
		|| k.startsWith(QStringLiteral("peak")) || k.startsWith(QStringLiteral("lowshelf"))
		|| k.startsWith(QStringLiteral("highshelf")) || k.startsWith(QStringLiteral("coarse"))
		|| k.startsWith(QStringLiteral("o1")) || k.startsWith(QStringLiteral("o2"))
		|| k.startsWith(QStringLiteral("o3")) || k.startsWith(QStringLiteral("f1"))
		|| k.startsWith(QStringLiteral("amp")) || k.startsWith(QStringLiteral("pan"))
		|| k == QStringLiteral("input_gain") || k == QStringLiteral("output_gain"))
	{
		return 1;
	}
	if (isSecondarySyncParam(key)) { return 3; }
	return 2;
}

void writeOut(const YAML::Node& node, OutputFormat fmt)
{
	QTextStream out(stdout);
	out << ProjectYamlFormat::serializeOutput(node, fmt);
}

YAML::Node cleanParamScalar(const QString& val, bool fullBlobs)
{
	constexpr int MaxInlineChars = 128;
	if (!fullBlobs && val.size() > MaxInlineChars)
	{
		return YAML::Node(toStd(QStringLiteral("<base64 blob, %1 chars; pass --full to expand>").arg(val.size())));
	}
	bool okInt = false;
	const qlonglong iv = val.toLongLong(&okInt);
	if (okInt && !(val.size() > 1 && val.startsWith(QLatin1Char('0'))))
	{
		return YAML::Node(static_cast<long long>(iv));
	}
	bool okDbl = false;
	const double dv = val.toDouble(&okDbl);
	if (okDbl && !val.isEmpty() && !(val.size() > 1 && val.startsWith(QLatin1Char('0')) && val[1] != QLatin1Char('.'))
		&& val != QStringLiteral("inf") && val != QStringLiteral("nan"))
	{
		return round4(dv);
	}
	return YAML::Node(toStd(val));
}

bool evaluateMixProfile(const AudioAnalysisReport& rep, const QString& profileName,
	YAML::Node& outNode, QString& errOut)
{
	struct MixProfileSpec
	{
		const char* name;
		double lufsMin;
		double lufsMax;
		double centroidMin;
		double centroidMax;
		double crestMin;
		double minSubRatio;
		double maxAirRatio;
	};
	static const std::vector<MixProfileSpec> profiles = {
		{"lofi-rap",  -20.5, -13.5, 220.0, 1200.0, 6.0, 0.04, 0.18},
		{"synthwave", -16.5,  -9.0, 350.0, 2100.0, 5.0, 0.04, 0.28},
		{"edm",       -15.0,  -7.5, 400.0, 2400.0, 4.5, 0.06, 0.35},
		{"acoustic",  -23.0, -14.0, 350.0, 1900.0, 7.5, 0.01, 0.25},
		{"pop",       -16.5,  -9.5, 450.0, 2300.0, 5.5, 0.03, 0.30},
		{"phonk",     -14.5,  -6.5, 250.0, 1800.0, 3.5, 0.10, 0.35},
		{"trap",      -15.5,  -7.5, 220.0, 1700.0, 4.0, 0.10, 0.35},
		{"dnb",       -14.0,  -6.5, 450.0, 2600.0, 4.0, 0.07, 0.38},
		{"house",     -15.0,  -7.5, 350.0, 2100.0, 4.5, 0.06, 0.35}
	};

	const QString low = profileName.trimmed().toLower();
	const MixProfileSpec* spec = nullptr;
	for (const auto& p : profiles)
	{
		if (low == QLatin1String(p.name)) { spec = &p; break; }
	}
	if (!spec)
	{
		errOut = QStringLiteral("Unknown --check-profile '%1' (expected: lofi-rap, synthwave, edm, acoustic, pop, phonk, trap, dnb, house)")
			.arg(profileName);
		return false;
	}

	QStringList warns;
	if (rep.isSilent)
	{
		warns.append(QStringLiteral("Audio is silent"));
	}
	else
	{
		if (rep.clippingSamples > 0)
		{
			warns.append(QStringLiteral("Clipping detected: %1 sample(s)").arg(rep.clippingSamples));
		}
		if (rep.peakDb > -0.5f)
		{
			warns.append(QStringLiteral("Master peak %1 dB is hot (> -0.5 dB); leave at least -1.0 dB headroom")
				.arg(rep.peakDb, 0, 'f', 2));
		}
		else if (rep.peakDb < -6.0f)
		{
			warns.append(QStringLiteral("Master peak %1 dB is quiet (< -6.0 dB)")
				.arg(rep.peakDb, 0, 'f', 2));
		}
		if (rep.lufsApproxDb < spec->lufsMin || rep.lufsApproxDb > spec->lufsMax)
		{
			warns.append(QStringLiteral("Loudness %1 LUFS outside %2 target (%3..%4 LUFS)")
				.arg(rep.lufsApproxDb, 0, 'f', 2)
				.arg(QLatin1String(spec->name))
				.arg(spec->lufsMin, 0, 'f', 1)
				.arg(spec->lufsMax, 0, 'f', 1));
		}
		if (rep.spectralCentroidHz < spec->centroidMin || rep.spectralCentroidHz > spec->centroidMax)
		{
			warns.append(QStringLiteral("Spectral centroid %1 Hz outside %2 target (%3..%4 Hz)")
				.arg(rep.spectralCentroidHz, 0, 'f', 0)
				.arg(QLatin1String(spec->name))
				.arg(spec->centroidMin, 0, 'f', 0)
				.arg(spec->centroidMax, 0, 'f', 0));
		}
		if (rep.lrCorrelation < 0.5f)
		{
			warns.append(QStringLiteral("Master L/R correlation %1 < 0.50 (phase cancellation risk in mono)")
				.arg(rep.lrCorrelation, 0, 'f', 2));
		}
		if (rep.crestFactorDb < spec->crestMin)
		{
			warns.append(QStringLiteral("Crest factor %1 dB < %2 dB (over-compressed for %3)")
				.arg(rep.crestFactorDb, 0, 'f', 2)
				.arg(spec->crestMin, 0, 'f', 1)
				.arg(QLatin1String(spec->name)));
		}
		if (rep.bandEnergyRatio[0] < spec->minSubRatio)
		{
			warns.append(QStringLiteral("Sub energy ratio %1 is low for %2 (expected >= %3)")
				.arg(rep.bandEnergyRatio[0], 0, 'f', 3)
				.arg(QLatin1String(spec->name))
				.arg(spec->minSubRatio, 0, 'f', 2));
		}
		if (rep.bandEnergyRatio[6] > spec->maxAirRatio)
		{
			warns.append(QStringLiteral("High/air energy ratio %1 is bright for %2 (expected <= %3)")
				.arg(rep.bandEnergyRatio[6], 0, 'f', 3)
				.arg(QLatin1String(spec->name))
				.arg(spec->maxAirRatio, 0, 'f', 2));
		}
	}

	YAML::Node node(YAML::NodeType::Map);
	node["profile"] = spec->name;
	node["pass"] = warns.isEmpty();
	YAML::Node wSeq(YAML::NodeType::Sequence);
	for (const QString& w : warns) { wSeq.push_back(toStd(w)); }
	node["warnings"] = wSeq;
	outNode = node;
	return true;
}

int parsePrerollBars(const QString& spec);

std::set<QString> findTracksWithPriorSustainedNotes(const QString& projectDir,
	const QString& barsSpec, const QString& prerollSpec)
{
	std::set<QString> result;
	if (barsSpec.isEmpty() || !ProjectYamlFormat::isProjectPath(projectDir)) { return result; }
	const QStringList bp = barsSpec.split(QLatin1Char('-'));
	const int startBar = std::max(1, bp[0].toInt());
	const int reqPreroll = parsePrerollBars(prerollSpec);
	const int actualPreroll = std::min(startBar - 1, reqPreroll);
	const tick_t sliceStartTick = static_cast<tick_t>(startBar - 1) * DefaultTicksPerBar;
	const tick_t renderStartTick = static_cast<tick_t>(startBar - 1 - actualPreroll) * DefaultTicksPerBar;
	if (renderStartTick <= 0) { return result; }

	const YamlCompileResult compiled = ProjectYamlFormat::compileProject(projectDir, false);
	if (!compiled.ok) { return result; }
	QDomDocument doc;
	if (!doc.setContent(compiled.compiledXml)) { return result; }

	const QDomElement tc = doc.documentElement()
		.firstChildElement(QStringLiteral("song"))
		.firstChildElement(QStringLiteral("trackcontainer"));
	int idx = 0;
	for (QDomElement tr = tc.firstChildElement(QStringLiteral("track"));
		!tr.isNull();
		tr = tr.nextSiblingElement(QStringLiteral("track")), ++idx)
	{
		const QString slug = idx < compiled.trackSlugs.size()
			? compiled.trackSlugs[idx]
			: MusicalNotation::slugify(tr.attribute(QStringLiteral("name")));
		bool hasSustained = false;
		for (QDomElement clip = tr.firstChildElement(QStringLiteral("midiclip"));
			!clip.isNull() && !hasSustained;
			clip = clip.nextSiblingElement(QStringLiteral("midiclip")))
		{
			const tick_t clipPos = clip.attribute(QStringLiteral("pos"), QStringLiteral("0")).toInt();
			for (QDomElement n = clip.firstChildElement(QStringLiteral("note"));
				!n.isNull();
				n = n.nextSiblingElement(QStringLiteral("note")))
			{
				const tick_t nStart = clipPos + n.attribute(QStringLiteral("pos"), QStringLiteral("0")).toInt();
				const tick_t nLen = n.attribute(QStringLiteral("len"), QStringLiteral("12")).toInt();
				if (nStart < renderStartTick && (nStart + nLen) > sliceStartTick)
				{
					hasSustained = true;
					break;
				}
			}
		}
		if (hasSustained) { result.insert(slug); }
	}
	return result;
}

QStringList knownEnumForParam(const QString& pluginName, const QString& paramKey)
{
	const QString p = pluginName.toLower();
	const QString k = paramKey.toLower();
	if (p == QStringLiteral("tripleoscillator"))
	{
		if (k == QStringLiteral("wavetype0") || k == QStringLiteral("wavetype1") || k == QStringLiteral("wavetype2"))
		{
			return {QStringLiteral("0=sine"), QStringLiteral("1=triangle"), QStringLiteral("2=saw"),
				QStringLiteral("3=square"), QStringLiteral("4=moogsaw"), QStringLiteral("5=exp"),
				QStringLiteral("6=noise"), QStringLiteral("7=user")};
		}
		if (k == QStringLiteral("modalgo1") || k == QStringLiteral("modalgo2") || k == QStringLiteral("modalgo3"))
		{
			return {QStringLiteral("0=PM"), QStringLiteral("1=AM"), QStringLiteral("2=MIX"),
				QStringLiteral("3=SYNC"), QStringLiteral("4=FM")};
		}
	}
	if (p == QStringLiteral("audiofileprocessor") && k == QStringLiteral("interp"))
	{
		return {QStringLiteral("0=none"), QStringLiteral("1=linear"), QStringLiteral("2=sinc_best")};
	}
	if (p == QStringLiteral("compressor") && k == QStringLiteral("stereoLink"))
	{
		return {QStringLiteral("0=unlinked"), QStringLiteral("1=maximum"), QStringLiteral("2=average"),
			QStringLiteral("3=minimum"), QStringLiteral("4=blend")};
	}
	if (k == QStringLiteral("ftype"))
	{
		return {QStringLiteral("0=LowPass"), QStringLiteral("1=HiPass"), QStringLiteral("2=BandPassCSG"),
			QStringLiteral("3=BandPassCZPG"), QStringLiteral("4=Notch"), QStringLiteral("5=AllPass"),
			QStringLiteral("6=Moog"), QStringLiteral("7=2xLowPass")};
	}
	return {};
}

//! Extract all serialized parameter (key -> value) from a saved QDomElement,
//! including both direct XML attributes and child AutomatableModel elements (e.g. logarithmic models).
std::map<QString, QString> extractSavedParams(const QDomElement& saved)
{
	std::map<QString, QString> params;
	const auto attrs = saved.attributes();
	for (int i = 0; i < attrs.count(); ++i)
	{
		const QString k = attrs.item(i).nodeName();
		params[k] = saved.attribute(k);
	}
	for (QDomElement child = saved.firstChildElement(); !child.isNull(); child = child.nextSiblingElement())
	{
		if (child.hasAttribute(QStringLiteral("value")) && child.firstChildElement().isNull())
		{
			const QString key = child.hasAttribute(QStringLiteral("nodename"))
				? child.attribute(QStringLiteral("nodename"))
				: child.tagName();
			if (!key.isEmpty() && params.count(key) == 0)
			{
				params[key] = child.attribute(QStringLiteral("value"));
			}
		}
	}
	return params;
}

//! Probe a SerializingObject's AutomatableModel children to discover exact XML/YAML parameter key names
std::map<const AutomatableModel*, QString> probeModelParamKeys(
	SerializingObject* obj, const QList<AutomatableModel*>& models)
{
	std::map<const AutomatableModel*, QString> result;
	if (!obj || models.isEmpty()) { return result; }

	auto captureParams = [&]() -> std::map<QString, QString>
	{
		QDomDocument doc(QStringLiteral("probe"));
		QDomElement root = doc.createElement(QStringLiteral("root"));
		doc.appendChild(root);
		const QDomElement saved = obj->saveState(doc, root);
		return extractSavedParams(saved);
	};

	std::vector<std::pair<AutomatableModel*, float>> snapshot;
	snapshot.reserve(models.size());
	for (AutomatableModel* m : models)
	{
		if (m) { snapshot.emplace_back(m, m->value<float>()); }
	}
	auto restoreAll = [&]()
	{
		for (const auto& [m, val] : snapshot)
		{
			QSignalBlocker blocker(m);
			m->setValue(val);
		}
	};

	const auto baseline = captureParams();
	std::vector<std::pair<AutomatableModel*, std::vector<QString>>> multiChanged;

	for (AutomatableModel* m : models)
	{
		if (!m) { continue; }
		const float orig = m->value<float>();
		const float minV = m->minValue<float>();
		const float maxV = m->maxValue<float>();
		const float stepV = std::max(m->step<float>(), 1e-4f);
		float probe = orig;
		if (std::fabs(maxV - orig) >= stepV * 0.5f) { probe = maxV; }
		else if (std::fabs(minV - orig) >= stepV * 0.5f) { probe = minV; }
		else { continue; }

		std::vector<QString> changed;
		{
			QSignalBlocker blocker(m);
			m->setValue(probe);
			const auto after = captureParams();
			m->setValue(orig);
			for (const auto& [k, v] : after)
			{
				const auto it = baseline.find(k);
				if (it == baseline.end() || it->second != v) { changed.push_back(k); }
			}
		}

		// Fallback for plugins that update serialized state via connected slots
		if (changed.empty())
		{
			m->setValue(probe);
			const auto after = captureParams();
			restoreAll();
			for (const auto& [k, v] : after)
			{
				const auto it = baseline.find(k);
				if (it == baseline.end() || it->second != v) { changed.push_back(k); }
			}
		}

		if (changed.size() == 1)
		{
			result[m] = changed.front();
		}
		else if (changed.size() > 1)
		{
			multiChanged.emplace_back(m, std::move(changed));
		}
	}

	// Disambiguate models that changed multiple keys by excluding already-claimed unique keys
	std::set<QString> claimed;
	for (const auto& [_, key] : result) { claimed.insert(key); }
	for (const auto& [m, keys] : multiChanged)
	{
		QString chosen;
		for (const QString& k : keys)
		{
			if (claimed.count(k) == 0)
			{
				chosen = k;
				break;
			}
		}
		if (chosen.isEmpty() && !keys.empty()) { chosen = keys.front(); }
		if (!chosen.isEmpty())
		{
			result[m] = chosen;
			claimed.insert(chosen);
		}
	}

	restoreAll();
	return result;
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
	if (!e.plugin.isEmpty()) { n["plugin"] = toStd(e.plugin); }
	if (!e.available) { n["available"] = false; }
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

int parsePrerollBars(const QString& spec)
{
	QString s = spec.trimmed().toLower();
	if (s.isEmpty()) { return 0; }
	if (s.endsWith(QLatin1Char('b'))) { s.chop(1); }
	bool ok = false;
	const int bars = s.toInt(&ok);
	return (ok && bars > 0) ? bars : 0;
}

bool trimLeadingSecondsWav(const QString& wavPath, double trimSec)
{
	if (trimSec <= 0.0) { return true; }
	SF_INFO inInfo{};
	SNDFILE* inSf = sf_open(wavPath.toUtf8().constData(), SFM_READ, &inInfo);
	if (!inSf) { return false; }

	const sf_count_t skipFrames = static_cast<sf_count_t>(std::llround(trimSec * inInfo.samplerate));
	if (skipFrames <= 0 || skipFrames >= inInfo.frames)
	{
		sf_close(inSf);
		return true;
	}

	const sf_count_t keepFrames = inInfo.frames - skipFrames;
	std::vector<float> buf(static_cast<std::size_t>(keepFrames) * static_cast<std::size_t>(inInfo.channels));
	sf_seek(inSf, skipFrames, SEEK_SET);
	const sf_count_t got = sf_readf_float(inSf, buf.data(), keepFrames);
	sf_close(inSf);

	SF_INFO outInfo = inInfo;
	outInfo.frames = 0;
	SNDFILE* outSf = sf_open(wavPath.toUtf8().constData(), SFM_WRITE, &outInfo);
	if (!outSf) { return false; }
	sf_writef_float(outSf, buf.data(), got);
	sf_close(outSf);
	return true;
}

struct RenderSyncOptions
{
	QString inputPath;
	QString outputPath;
	QString stemsOutputDir; // optional: also export per-track stems in the same Engine session
	ProjectRenderer::ExportFileFormat format = ProjectRenderer::ExportFileFormat::Wave;
	OutputSettings settings{44100, 192, OutputSettings::BitDepth::Depth16Bit, OutputSettings::StereoMode::JointStereo};
	bool stemsMode = false;
	bool uniformLength = true; // align stem length to full project length when --bars is not specified
	bool bypassMasterFx = false; // bypass Master FX chain for primary render
	bool bypassMasterFxForStems = false; // bypass Master FX chain for per-track stems (e.g. mix-report)
	int jobs = 0; // 0 = auto parallel workers, 1 = sequential in-process
	QString barsSpec;
	QString prerollSpec;
	QString tracksFilter;
};

struct RenderSyncResult
{
	bool ok = false;
	QString error;
	QStringList warnings;
	std::vector<std::pair<QString, QString>> renderedStems; // (slug, filePath)
};

RenderSyncResult renderProjectSync(const RenderSyncOptions& ro)
{
	RenderSyncResult res;
	Engine::init(true);
	Song* song = Engine::getSong();

	QTemporaryDir tmpDir;
	QString loadPath = ro.inputPath;
	QStringList yamlTrackSlugs;

	if (ProjectYamlFormat::isProjectPath(ro.inputPath))
	{
		const YamlCompileResult compiled = ProjectYamlFormat::compileProject(ro.inputPath, false);
		for (const auto& d : compiled.diagnostics)
		{
			if (d.severity == YamlDiagnostic::Severity::Warning)
			{
				res.warnings.append(QStringLiteral("%1: %2").arg(d.file, d.message));
			}
		}
		if (!compiled.ok)
		{
			const auto errIt = std::find_if(compiled.diagnostics.begin(), compiled.diagnostics.end(),
				[](const YamlDiagnostic& d) { return d.severity == YamlDiagnostic::Severity::Error; });
			res.error = (errIt == compiled.diagnostics.end())
				? QStringLiteral("Failed to compile YAML project")
				: QStringLiteral("%1:%2: %3").arg(errIt->file).arg(errIt->line).arg(errIt->message);
			Engine::destroy();
			return res;
		}
		yamlTrackSlugs = compiled.trackSlugs;
		DataFile df(compiled.compiledXml);
		loadPath = tmpDir.filePath(QStringLiteral("compiled.mmp"));
		if (!df.writeFile(loadPath))
		{
			res.error = QStringLiteral("Failed to stage compiled project XML");
			Engine::destroy();
			return res;
		}
	}

	song->loadProject(loadPath);
	if (song->hasErrors())
	{
		const QString summary = song->errorSummary().trimmed();
		for (const QString& line : summary.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
		{
			res.warnings.append(line.trimmed());
		}
	}

	// Build authoritative Track* -> slug mapping
	std::map<const Track*, QString> trackSlugMap;
	QStringList availableSlugs;
	const auto& tracks = song->tracks();
	for (std::size_t i = 0; i < tracks.size(); ++i)
	{
		Track* tr = tracks[i];
		const QString slug = (static_cast<int>(i) < yamlTrackSlugs.size())
			? yamlTrackSlugs[static_cast<int>(i)]
			: QStringLiteral("%1_%2")
				.arg(static_cast<int>(i + 1), 2, 10, QLatin1Char('0'))
				.arg(MusicalNotation::slugify(tr->name(), QStringLiteral("track")));
		trackSlugMap[tr] = slug;
		if (tr->type() != Track::Type::Automation)
		{
			availableSlugs.append(slug);
		}
	}

	// Optional track filter (--tracks slug1,slug2)
	if (!ro.tracksFilter.isEmpty())
	{
		std::set<QString> keep;
		for (const QString& part : ro.tracksFilter.split(QLatin1Char(','), Qt::SkipEmptyParts))
		{
			keep.insert(part.trimmed().toLower());
		}
		int matchCount = 0;
		for (std::size_t i = 0; i < tracks.size(); ++i)
		{
			Track* tr = tracks[i];
			if (tr->type() == Track::Type::Automation) { continue; }
			const QString folderSlug = trackSlugMap[tr].toLower();
			const QString plainSlug = MusicalNotation::slugify(tr->name()).toLower();
			const QString nameLow = tr->name().toLower();
			const bool matched = keep.count(folderSlug) > 0 || keep.count(plainSlug) > 0 || keep.count(nameLow) > 0;
			if (matched) { ++matchCount; }
			else { tr->setMuted(true); }
		}
		if (matchCount == 0)
		{
			res.error = QStringLiteral("No tracks matched --tracks '%1'. Available slugs: %2")
				.arg(ro.tracksFilter, availableSlugs.join(QStringLiteral(", ")));
			Engine::destroy();
			return res;
		}
	}

	// Optional partial bar range (--bars START-END, 1-based inclusive) with optional --preroll
	double trimPrerollSec = 0.0;
	if (!ro.barsSpec.isEmpty())
	{
		const QStringList parts = ro.barsSpec.split(QLatin1Char('-'));
		const int startBar = std::max(1, parts[0].toInt());
		const int endBar = parts.size() > 1 ? std::max(startBar, parts[1].toInt()) : startBar;
		const int reqPreroll = parsePrerollBars(ro.prerollSpec);
		const int actualPreroll = std::min(startBar - 1, reqPreroll);
		const int renderStartBar = startBar - actualPreroll;

		auto& tl = song->getTimeline(Song::PlayMode::Song);
		tl.setLoopPoints(TimePos(renderStartBar - 1, 0), TimePos(endBar, 0));
		song->setRenderBetweenMarkers(true);

		if (actualPreroll > 0)
		{
			const double bpm = std::max<double>(1.0, song->getTempo());
			const auto& ts = song->getTimeSigModel();
			const double beatsPerBar = static_cast<double>(ts.getNumerator()) * (4.0 / std::max(1, ts.getDenominator()));
			trimPrerollSec = static_cast<double>(actualPreroll) * beatsPerBar * (60.0 / bpm);
		}
	}
	else if (ro.uniformLength && (ro.stemsMode || !ro.stemsOutputDir.isEmpty()))
	{
		// Lock render end to full project length before muting individual tracks so all stems align in length
		song->updateLength();
		const bar_t fullBars = std::max<bar_t>(1, song->length());
		auto& tl = song->getTimeline(Song::PlayMode::Song);
		tl.setLoopPoints(TimePos(0, 0), TimePos(fullBars, 0));
		song->setRenderBetweenMarkers(true);
	}

	if (ro.stemsMode)
	{
		QDir().mkpath(ro.outputPath);
	}
	else
	{
		QDir().mkpath(QFileInfo(ro.outputPath).absolutePath());
	}

	auto setMasterFxEnabled = [&](bool enabled)
	{
		if (auto* mixer = Engine::mixer())
		{
			if (auto* masterCh = mixer->mixerChannel(0))
			{
				masterCh->m_fxChain.enabledModel().setValue(enabled);
			}
		}
	};

	const bool masterFxInitiallyEnabled = Engine::mixer() && Engine::mixer()->mixerChannel(0)
		? Engine::mixer()->mixerChannel(0)->m_fxChain.enabledModel().value()
		: false;

	if (ro.bypassMasterFx || (ro.stemsMode && ro.bypassMasterFxForStems))
	{
		setMasterFxEnabled(false);
	}

	QEventLoop loop;
	auto rm = std::make_unique<RenderManager>(ro.settings, ro.format, ro.outputPath);
	rm->setTrackSlugs(trackSlugMap);
	QObject::connect(rm.get(), &RenderManager::finished, &loop, &QEventLoop::quit);

	if (ro.stemsMode) { rm->renderTracks(); }
	else { rm->renderProject(); }

	loop.exec();
	res.renderedStems = rm->renderedStems();
	rm.reset();

	if (!ro.stemsMode && !ro.stemsOutputDir.isEmpty())
	{
		if (ro.bypassMasterFxForStems) { setMasterFxEnabled(false); }
		else { setMasterFxEnabled(masterFxInitiallyEnabled); }
		QDir().mkpath(ro.stemsOutputDir);
		QEventLoop stemLoop;
		auto srm = std::make_unique<RenderManager>(ro.settings, ro.format, ro.stemsOutputDir);
		srm->setTrackSlugs(trackSlugMap);
		QObject::connect(srm.get(), &RenderManager::finished, &stemLoop, &QEventLoop::quit);
		srm->renderTracks();
		stemLoop.exec();
		res.renderedStems = srm->renderedStems();
		srm.reset();
	}

	Engine::destroy();

	// Trim preroll from output WAV file(s) if requested
	if (trimPrerollSec > 0.0)
	{
		if (ro.format == ProjectRenderer::ExportFileFormat::Wave)
		{
			if (!ro.stemsMode)
			{
				trimLeadingSecondsWav(ro.outputPath, trimPrerollSec);
			}
			for (const auto& [slug, path] : res.renderedStems)
			{
				trimLeadingSecondsWav(path, trimPrerollSec);
			}
		}
		else
		{
			res.warnings.append(QStringLiteral("--preroll trimming is only applied to WAV output; non-WAV output includes preroll bars"));
		}
	}

	res.ok = true;
	return res;
}

//! Run parallel subprocess workers for multi-stem rendering (render --stems or mix-report)
//! when jobs != 1 and input is a Codepositor YAML project with multiple renderable tracks.
RenderSyncResult renderProjectParallelIfEligible(const RenderSyncOptions& ro)
{
	const bool wantsStems = ro.stemsMode || !ro.stemsOutputDir.isEmpty();
	const int requestedJobs = ro.jobs;
	const int hwThreads = std::max(1, QThread::idealThreadCount());
	const int effectiveJobs = (requestedJobs > 0) ? requestedJobs : hwThreads;

	if (!wantsStems || effectiveJobs <= 1 || !ProjectYamlFormat::isProjectPath(ro.inputPath))
	{
		return renderProjectSync(ro);
	}

	const ProjectSummary summary = ProjectYamlFormat::inspectProject(ro.inputPath);
	if (!summary.ok)
	{
		return renderProjectSync(ro); // preserve exact compile error handling
	}

	// Collect unmuted renderable track slugs in ascending order
	std::set<QString> keepFilter;
	if (!ro.tracksFilter.isEmpty())
	{
		for (const QString& part : ro.tracksFilter.split(QLatin1Char(','), Qt::SkipEmptyParts))
		{
			keepFilter.insert(part.trimmed().toLower());
		}
	}

	QStringList targetSlugs;
	for (const auto& t : summary.tracks)
	{
		if (t.muted || (t.type != QStringLiteral("instrument") && t.type != QStringLiteral("sample")))
		{
			continue;
		}
		if (!keepFilter.empty())
		{
			const QString fSlug = t.slug.toLower();
			const QString pSlug = MusicalNotation::slugify(t.name).toLower();
			const QString nLow = t.name.toLower();
			if (keepFilter.count(fSlug) == 0 && keepFilter.count(pSlug) == 0 && keepFilter.count(nLow) == 0)
			{
				continue;
			}
		}
		targetSlugs.append(t.slug);
	}

	const int totalTasks = targetSlugs.size() + (ro.stemsMode ? 0 : 1);
	if (totalTasks <= 1)
	{
		return renderProjectSync(ro);
	}

	RenderSyncResult res;
	for (const auto& d : summary.diagnostics)
	{
		if (d.severity == YamlDiagnostic::Severity::Warning)
		{
			res.warnings.append(QStringLiteral("%1: %2").arg(d.file, d.message));
		}
	}

	const QString stemsDir = ro.stemsMode ? ro.outputPath : ro.stemsOutputDir;
	QDir().mkpath(stemsDir);
	if (!ro.stemsMode)
	{
		QDir().mkpath(QFileInfo(ro.outputPath).absolutePath());
	}

	const QString ext = ProjectRenderer::getFileExtensionFromFormat(ro.format);
	QString effectiveBars = ro.barsSpec;
	if (effectiveBars.isEmpty() && ro.uniformLength && summary.lengthBars > 0)
	{
		effectiveBars = QStringLiteral("1-%1").arg(summary.lengthBars);
	}

	QString audioFmtOpt = ext;
	if (audioFmtOpt.startsWith(QLatin1Char('.'))) { audioFmtOpt.remove(0, 1); }

	struct WorkerJob
	{
		QString slug; // empty for master
		QString outFile;
		QStringList cliArgs;
	};
	std::vector<WorkerJob> queue;

	auto buildBaseArgs = [&](const QString& outFile, const QString& trackSlug, bool useBars, bool bypassMasterFx) -> QStringList
	{
		QStringList a;
		a << QStringLiteral("render") << ro.inputPath << QStringLiteral("-o") << outFile
		  << QStringLiteral("-f") << audioFmtOpt
		  << QStringLiteral("-s") << QString::number(ro.settings.getSampleRate())
		  << QStringLiteral("-b") << QString::number(ro.settings.bitrate())
		  << QStringLiteral("--jobs") << QStringLiteral("1");
		if (ro.settings.getBitDepth() == OutputSettings::BitDepth::Depth32Bit)
		{
			a << QStringLiteral("--float");
		}
		if (useBars && !effectiveBars.isEmpty())
		{
			a << QStringLiteral("--bars") << effectiveBars;
		}
		else if (!useBars && !ro.barsSpec.isEmpty())
		{
			a << QStringLiteral("--bars") << ro.barsSpec;
		}
		if (!ro.prerollSpec.isEmpty())
		{
			a << QStringLiteral("--preroll") << ro.prerollSpec;
		}
		if (!trackSlug.isEmpty())
		{
			a << QStringLiteral("--tracks") << trackSlug;
		}
		if (bypassMasterFx)
		{
			a << QStringLiteral("--bypass-master-fx");
		}
		return a;
	};

	if (!ro.stemsMode)
	{
		queue.push_back(WorkerJob{QString(), ro.outputPath, buildBaseArgs(ro.outputPath, QString(), false, ro.bypassMasterFx)});
	}
	const bool stemBypass = ro.bypassMasterFx || ro.bypassMasterFxForStems;
	for (const QString& slug : targetSlugs)
	{
		const QString stemFile = QDir(stemsDir).filePath(slug + ext);
		queue.push_back(WorkerJob{slug, stemFile, buildBaseArgs(stemFile, slug, true, stemBypass)});
		res.renderedStems.push_back({slug, stemFile});
	}

	const QString selfBin = QCoreApplication::applicationFilePath();
	const int maxParallel = std::min<int>(effectiveJobs, static_cast<int>(queue.size()));

	std::size_t nextIdx = 0;
	int activeCount = 0;
	bool failed = false;
	QString firstErr;
	QEventLoop loop;
	std::vector<std::unique_ptr<QProcess>> procs(queue.size());

	std::function<void()> launchMore = [&]()
	{
		while (!failed && activeCount < maxParallel && nextIdx < queue.size())
		{
			const std::size_t idx = nextIdx++;
			auto proc = std::make_unique<QProcess>();
			QProcess* rawProc = proc.get();
			procs[idx] = std::move(proc);
			++activeCount;

			QObject::connect(rawProc,
				static_cast<void(QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished),
				[&, rawProc](int exitCode, QProcess::ExitStatus status)
				{
					--activeCount;
					if (status != QProcess::NormalExit || exitCode != 0)
					{
						if (!failed)
						{
							failed = true;
							const QString errTxt = QString::fromUtf8(rawProc->readAllStandardError()).trimmed();
							firstErr = errTxt.isEmpty()
								? QStringLiteral("Stem render worker exited with code %1").arg(exitCode)
								: errTxt;
						}
					}
					if (!failed && nextIdx < queue.size())
					{
						launchMore();
					}
					else if (activeCount == 0)
					{
						loop.quit();
					}
				});

			QObject::connect(rawProc, &QProcess::errorOccurred, [&, rawProc](QProcess::ProcessError)
			{
				if (rawProc->state() == QProcess::NotRunning && !failed)
				{
					failed = true;
					firstErr = QStringLiteral("Failed to launch render worker process: ") + rawProc->errorString();
					--activeCount;
					if (activeCount == 0) { loop.quit(); }
				}
			});

			rawProc->start(selfBin, queue[idx].cliArgs);
		}
	};

	launchMore();
	if (activeCount > 0) { loop.exec(); }

	if (failed)
	{
		res.ok = false;
		res.error = firstErr;
		return res;
	}

	res.ok = true;
	return res;
}

QString subPluginCacheSuffix(const YAML::Node& keyNode)
{
	if (!keyNode || !keyNode.IsMap()) { return QString(); }
	QStringList parts;
	for (const auto& kv : keyNode)
	{
		parts.append(QString::fromStdString(kv.first.as<std::string>(""))
			+ QLatin1Char('=') + QString::fromStdString(kv.second.as<std::string>("")));
	}
	parts.sort();
	return parts.join(QLatin1Char('&'));
}

Plugin::Descriptor::SubPluginFeatures::Key buildSubPluginKeyFromYaml(
	const Plugin::Descriptor* desc, const YAML::Node& keyNode)
{
	Plugin::Descriptor::SubPluginFeatures::Key::AttributeMap attrs;
	if (keyNode && keyNode.IsMap())
	{
		for (const auto& kv : keyNode)
		{
			attrs[QString::fromStdString(kv.first.as<std::string>(""))] =
				QString::fromStdString(kv.second.as<std::string>(""));
		}
	}
	return Plugin::Descriptor::SubPluginFeatures::Key(desc, QString(), attrs);
}

QString formatSubPluginSelector(const QString& containerName, const Plugin::Descriptor::SubPluginFeatures::Key& key)
{
	const QString low = containerName.toLower();
	if (low == QStringLiteral("lv2effect") || low == QStringLiteral("lv2instrument"))
	{
		const QString uri = key.attributes.value(QStringLiteral("uri"));
		return QStringLiteral("lv2:") + (uri.isEmpty() ? key.name : uri);
	}
	if (low == QStringLiteral("ladspaeffect"))
	{
		const QString file = key.attributes.value(QStringLiteral("file"));
		const QString plug = key.attributes.value(QStringLiteral("plugin"));
		if (!file.isEmpty() && !plug.isEmpty())
		{
			return QStringLiteral("ladspa:%1:%2").arg(file, plug);
		}
		return QStringLiteral("ladspa:") + (!plug.isEmpty() ? plug : key.name);
	}
	return containerName;
}

bool resolveSubPluginSelector(const QString& rawSelector, QString& containerOut,
	Plugin::Descriptor::SubPluginFeatures::Key& keyOut, Plugin::Type& typeOut, QString& errOut)
{
	const bool isLv2 = rawSelector.startsWith(QStringLiteral("lv2:"), Qt::CaseInsensitive);
	const bool isLadspa = rawSelector.startsWith(QStringLiteral("ladspa:"), Qt::CaseInsensitive);
	if (!isLv2 && !isLadspa) { return false; }

	const QString query = rawSelector.mid(isLv2 ? 4 : 7).trimmed();
	if (query.isEmpty())
	{
		errOut = QStringLiteral("Empty sub-plugin selector '%1'").arg(rawSelector);
		return false;
	}

	const QStringList containers = isLv2
		? QStringList{QStringLiteral("lv2effect"), QStringLiteral("lv2instrument")}
		: QStringList{QStringLiteral("ladspaeffect")};

	QStringList partialMatches;
	for (const QString& cName : containers)
	{
		const auto info = getPluginFactory()->pluginInfo(cName.toUtf8().constData());
		if (info.isNull() || !info.descriptor || !info.descriptor->subPluginFeatures) { continue; }
		Plugin::Descriptor::SubPluginFeatures::KeyList keys;
		info.descriptor->subPluginFeatures->listSubPluginKeys(info.descriptor, keys);
		for (const auto& k : keys)
		{
			const QString sel = formatSubPluginSelector(cName, k);
			const QString uri = k.attributes.value(QStringLiteral("uri"));
			const QString file = k.attributes.value(QStringLiteral("file"));
			const QString plug = k.attributes.value(QStringLiteral("plugin"));
			const QString disp = k.displayName();

			const bool exact = (sel.compare(rawSelector, Qt::CaseInsensitive) == 0)
				|| (!uri.isEmpty() && uri.compare(query, Qt::CaseInsensitive) == 0)
				|| (!plug.isEmpty() && plug.compare(query, Qt::CaseInsensitive) == 0)
				|| (!file.isEmpty() && !plug.isEmpty()
					&& QStringLiteral("%1:%2").arg(file, plug).compare(query, Qt::CaseInsensitive) == 0)
				|| (disp.compare(query, Qt::CaseInsensitive) == 0);
			if (exact)
			{
				containerOut = cName;
				keyOut = k;
				typeOut = info.descriptor->type;
				return true;
			}

			if (sel.contains(query, Qt::CaseInsensitive) || disp.contains(query, Qt::CaseInsensitive)
				|| plug.contains(query, Qt::CaseInsensitive))
			{
				if (partialMatches.isEmpty())
				{
					containerOut = cName;
					keyOut = k;
					typeOut = info.descriptor->type;
				}
				partialMatches.append(sel);
			}
		}
	}

	if (partialMatches.size() == 1) { return true; }
	if (partialMatches.size() > 1)
	{
		errOut = QStringLiteral("Ambiguous sub-plugin selector '%1'; matches: %2")
			.arg(rawSelector, partialMatches.mid(0, 6).join(QStringLiteral(", ")));
		return false;
	}
	errOut = QStringLiteral("Sub-plugin '%1' not found. Run 'codepositor list-effects --all' or 'list-instruments --all'.").arg(rawSelector);
	return false;
}

void runStrictPluginValidation(const QString& projectRoot, std::vector<YamlDiagnostic>& diagnostics,
	const QString& singleFileFilter = QString())
{
	const QString filterAbs = singleFileFilter.isEmpty()
		? QString()
		: QFileInfo(QFileInfo(singleFileFilter).isAbsolute()
			? singleFileFilter
			: QDir(projectRoot).filePath(singleFileFilter)).absoluteFilePath();
	auto matchesFileFilter = [&](const QString& path) -> bool
	{
		return filterAbs.isEmpty() || QFileInfo(path).absoluteFilePath() == filterAbs;
	};

	// Upgrade missing mixer_channel warnings to errors in strict mode
	for (auto& d : diagnostics)
	{
		if (d.severity == YamlDiagnostic::Severity::Warning
			&& (d.message.contains(QStringLiteral("mixer channel")) || d.message.contains(QStringLiteral("sends to channel"))))
		{
			d.severity = YamlDiagnostic::Severity::Error;
		}
	}

	Engine::init(true);
	PluginFactory::setupSearchPaths();

	static const std::set<QString> validEldataAttrs = {
		QStringLiteral("fwet"), QStringLiteral("ftype"), QStringLiteral("fcut"), QStringLiteral("fres")
	};
	static const std::set<QString> validEldataChildren = {
		QStringLiteral("elvol"), QStringLiteral("elcut"), QStringLiteral("elres")
	};
	static const std::set<QString> validEnvAttrs = {
		QStringLiteral("pdel"), QStringLiteral("att"), QStringLiteral("hold"), QStringLiteral("dec"),
		QStringLiteral("sustain"), QStringLiteral("rel"), QStringLiteral("amt"),
		QStringLiteral("lshp"), QStringLiteral("lpdel"), QStringLiteral("latt"),
		QStringLiteral("lspd"), QStringLiteral("lamt"), QStringLiteral("x100"),
		QStringLiteral("ctlenvamt"), QStringLiteral("userwavefile")
	};

	auto validateEldataNode = [&](const YAML::Node& eldataNode, const QString& filePath)
	{
		if (!eldataNode || !eldataNode.IsMap()) { return; }
		if (const YAML::Node attrs = eldataNode["attrs"]; attrs && attrs.IsMap())
		{
			for (const auto& kv : attrs)
			{
				const QString k = QString::fromStdString(kv.first.as<std::string>(""));
				if (validEldataAttrs.count(k) == 0)
				{
					const QString hint = findClosestString(k, validEldataAttrs);
					const auto mark = kv.first.Mark();
					QString msg = QStringLiteral("Unknown eldata attribute '%1'").arg(k);
					if (!hint.isEmpty()) { msg += QStringLiteral(" (did you mean '%1'?)").arg(hint); }
					diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, filePath,
						mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0, msg});
				}
			}
		}
		if (const YAML::Node children = eldataNode["children"]; children && children.IsSequence())
		{
			for (const auto& ch : children)
			{
				if (!ch.IsMap() || !ch["tag"]) { continue; }
				const QString tag = QString::fromStdString(ch["tag"].as<std::string>(""));
				if (tag == QStringLiteral("automatablemodel") || tag == QStringLiteral("connection")
					|| validEldataAttrs.count(tag) > 0)
				{
					continue;
				}
				if (validEldataChildren.count(tag) == 0)
				{
					const QString hint = findClosestString(tag, validEldataChildren);
					const auto mark = ch["tag"].Mark();
					QString msg = QStringLiteral("Unknown eldata child tag '%1' (valid: elvol, elcut, elres)").arg(tag);
					if (!hint.isEmpty()) { msg += QStringLiteral(" (did you mean '%1'?)").arg(hint); }
					diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, filePath,
						mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0, msg});
					continue;
				}
				if (const YAML::Node eAttrs = ch["attrs"]; eAttrs && eAttrs.IsMap())
				{
					for (const auto& kv : eAttrs)
					{
						const QString k = QString::fromStdString(kv.first.as<std::string>(""));
						if (validEnvAttrs.count(k) == 0)
						{
							const auto mark = kv.first.Mark();
							QString msg;
							if (k == QStringLiteral("sus"))
							{
								msg = QStringLiteral("Legacy inverted attribute 'sus' in %1 (did you mean 'sustain'?)").arg(tag);
							}
							else
							{
								const QString hint = findClosestString(k, validEnvAttrs);
								msg = QStringLiteral("Unknown attribute '%1' in eldata/%2").arg(k, tag);
								if (!hint.isEmpty()) { msg += QStringLiteral(" (did you mean '%1'?)").arg(hint); }
							}
							diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, filePath,
								mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0, msg});
						}
					}
				}
			}
		}
	};

	std::map<QString, std::set<QString>> instValidKeys;
	std::map<QString, std::pair<QString, std::set<QString>>> effValidInfo; // name -> (controls_tag, valid attrs)

	auto getInstrumentKeys = [&](const QString& instName,
		const YAML::Node& pluginKeyNode = YAML::Node()) -> std::optional<std::set<QString>>
	{
		const QString low = instName.trimmed().toLower();
		const QString suffix = subPluginCacheSuffix(pluginKeyNode);
		const QString cacheKey = suffix.isEmpty() ? low : (low + QLatin1Char('|') + suffix);
		if (const auto it = instValidKeys.find(cacheKey); it != instValidKeys.end()) { return it->second; }

		const auto info = getPluginFactory()->pluginInfo(low.toUtf8().constData());
		if (info.isNull() || !info.descriptor || info.descriptor->type != Plugin::Type::Instrument)
		{
			return std::nullopt;
		}

		std::set<QString> keys;
		if (auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong())))
		{
			Instrument* inst = nullptr;
			if (pluginKeyNode && pluginKeyNode.IsMap() && pluginKeyNode.size() > 0)
			{
				const auto subKey = buildSubPluginKeyFromYaml(info.descriptor, pluginKeyNode);
				inst = track->loadInstrument(low, &subKey);
			}
			else
			{
				inst = track->loadInstrument(low);
			}
			if (inst)
			{
				QDomDocument doc(QStringLiteral("strict"));
				QDomElement root = doc.createElement(QStringLiteral("root"));
				doc.appendChild(root);
				const QDomElement saved = inst->saveState(doc, root);
				for (const auto& [k, _] : extractSavedParams(saved))
				{
					keys.insert(k);
				}
			}
		}
		instValidKeys[cacheKey] = keys;
		return keys;
	};

	auto getEffectInfo = [&](const QString& effName,
		const YAML::Node& pluginKeyNode = YAML::Node()) -> std::optional<std::pair<QString, std::set<QString>>>
	{
		const QString low = effName.trimmed().toLower();
		const QString suffix = subPluginCacheSuffix(pluginKeyNode);
		const QString cacheKey = suffix.isEmpty() ? low : (low + QLatin1Char('|') + suffix);
		if (const auto it = effValidInfo.find(cacheKey); it != effValidInfo.end()) { return it->second; }

		const auto info = getPluginFactory()->pluginInfo(low.toUtf8().constData());
		if (info.isNull() || !info.descriptor || info.descriptor->type != Plugin::Type::Effect)
		{
			return std::nullopt;
		}

		EffectChain chain(nullptr);
		Effect* eff = nullptr;
		if (pluginKeyNode && pluginKeyNode.IsMap() && pluginKeyNode.size() > 0)
		{
			auto subKey = buildSubPluginKeyFromYaml(info.descriptor, pluginKeyNode);
			eff = Effect::instantiate(low, &chain, &subKey);
		}
		else
		{
			eff = Effect::instantiate(low, &chain, nullptr);
		}
		if (!eff || !eff->isOkay())
		{
			delete eff;
			return std::nullopt;
		}
		QString ctrlTag;
		std::set<QString> keys;
		if (EffectControls* ctrls = eff->controls())
		{
			ctrlTag = ctrls->nodeName();
			QDomDocument doc(QStringLiteral("strict"));
			QDomElement root = doc.createElement(QStringLiteral("root"));
			doc.appendChild(root);
			const QDomElement saved = ctrls->saveState(doc, root);
			for (const auto& [k, _] : extractSavedParams(saved))
			{
				keys.insert(k);
			}
		}
		delete eff;
		effValidInfo[cacheKey] = {ctrlTag, keys};
		return effValidInfo[cacheKey];
	};

	auto validateFxChainNode = [&](const YAML::Node& fxNode, const QString& filePath)
	{
		if (!fxNode || !fxNode.IsMap() || !fxNode["effects"] || !fxNode["effects"].IsSequence()) { return; }
		for (const auto& eNode : fxNode["effects"])
		{
			if (!eNode.IsMap() || !eNode["name"]) { continue; }
			const QString effName = QString::fromStdString(eNode["name"].as<std::string>(""));
			const auto effInfo = getEffectInfo(effName, eNode["plugin_key"]);
			if (!effInfo.has_value())
			{
				const auto mark = eNode["name"].Mark();
				diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, filePath,
					mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0,
					QStringLiteral("Effect plugin '%1' is not installed in this build").arg(effName)});
				continue;
			}
			const auto& [expectedTag, validAttrs] = *effInfo;
			if (const YAML::Node controls = eNode["controls"]; controls && controls.IsSequence())
			{
				for (const auto& cNode : controls)
				{
					if (!cNode.IsMap() || !cNode["tag"]) { continue; }
					const QString tag = QString::fromStdString(cNode["tag"].as<std::string>(""));
					if (!expectedTag.isEmpty() && tag != expectedTag)
					{
						const auto mark = cNode["tag"].Mark();
						diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, filePath,
							mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0,
							QStringLiteral("Invalid controls tag '%1' for effect '%2' (expected '%3')")
								.arg(tag, effName, expectedTag)});
					}
					if (const YAML::Node attrs = cNode["attrs"]; attrs && attrs.IsMap() && !validAttrs.empty())
					{
						const bool isWaveShaper = (effName.trimmed().toLower() == QStringLiteral("waveshaper"));
						for (const auto& kv : attrs)
						{
							const QString k = QString::fromStdString(kv.first.as<std::string>(""));
							if (isWaveShaper && (k == QStringLiteral("curve") || k == QStringLiteral("drive")))
							{
								continue;
							}
							if (validAttrs.count(k) == 0)
							{
								const QString hint = findClosestString(k, validAttrs);
								const auto mark = kv.first.Mark();
								QString msg = QStringLiteral("Unknown control attribute '%1' for effect '%2'")
									.arg(k, effName);
								if (!hint.isEmpty()) { msg += QStringLiteral(" (did you mean '%1'?)").arg(hint); }
								diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, filePath,
									mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0, msg});
							}
						}

						// Warn when compressor enables limiter without peakmode: 1 and rms: 0
						if (effName.trimmed().toLower() == QStringLiteral("compressor") && attrs["limiter"])
						{
							const double limVal = attrs["limiter"].as<double>(0.0);
							if (limVal >= 0.5)
							{
								const double peakVal = attrs["peakmode"] ? attrs["peakmode"].as<double>(0.0) : 0.0;
								const double rmsVal = attrs["rms"] ? attrs["rms"].as<double>(1.0) : 1.0;
								if (peakVal < 0.5 || rmsVal > 0.0)
								{
									const auto mark = attrs["limiter"].Mark();
									diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Warning, filePath,
										mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0,
										QStringLiteral("compressor sets 'limiter: 1' without 'peakmode: 1, rms: 0' "
											"(LMMS defaults to rms: 1, peakmode: 0 which allows transient peaks past threshold)")});
								}
							}
						}
					}
					if (const YAML::Node children = cNode["children"]; children && children.IsSequence() && !validAttrs.empty())
					{
						for (const auto& ch : children)
						{
							if (!ch.IsMap() || !ch["tag"]) { continue; }
							const QString k = QString::fromStdString(ch["tag"].as<std::string>(""));
							if (k == QStringLiteral("automatablemodel") || k == QStringLiteral("connection"))
							{
								continue;
							}
							if (validAttrs.count(k) == 0)
							{
								const QString hint = findClosestString(k, validAttrs);
								const auto mark = ch["tag"].Mark();
								QString msg = QStringLiteral("Unknown control child '%1' for effect '%2'")
									.arg(k, effName);
								if (!hint.isEmpty()) { msg += QStringLiteral(" (did you mean '%1'?)").arg(hint); }
								diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, filePath,
									mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0, msg});
							}
						}
					}
				}
			}
		}
	};

	// Validate all tracks
	const QDir tracksDir(QDir(projectRoot).filePath(QStringLiteral("tracks")));
	if (tracksDir.exists())
	{
		for (const QString& sub : tracksDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
		{
			const QString trackFile = tracksDir.filePath(sub + QStringLiteral("/track.yaml"));
			if (!QFileInfo::exists(trackFile) || !matchesFileFilter(trackFile)) { continue; }
			try
			{
				const YAML::Node node = YAML::LoadFile(toStd(trackFile));
				if (!node || !node.IsMap()) { continue; }
				const QString typeStr = node["type"] ? QString::fromStdString(node["type"].as<std::string>("instrument")).toLower()
					: QStringLiteral("instrument");
				if (typeStr == QStringLiteral("instrument"))
				{
					QString instName;
					if (node["instrument"])
					{
						instName = QString::fromStdString(node["instrument"].as<std::string>(""));
					}
					else if (node["preset"])
					{
						const QString pRef = QString::fromStdString(node["preset"].as<std::string>(""));
						const QString pPath = QFileInfo(pRef).isAbsolute() ? pRef : QDir(projectRoot).filePath(pRef);
						if (QFileInfo::exists(pPath))
						{
							const YAML::Node pNode = YAML::LoadFile(toStd(pPath));
							if (pNode && pNode["instrument"])
							{
								instName = QString::fromStdString(pNode["instrument"].as<std::string>(""));
							}
						}
					}
					if (instName.isEmpty()) { instName = QStringLiteral("tripleoscillator"); }

					const auto validKeys = getInstrumentKeys(instName, node["plugin_key"]);
					if (!validKeys.has_value())
					{
						const auto mark = node["instrument"] ? node["instrument"].Mark() : node.Mark();
						diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, trackFile,
							mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0,
							QStringLiteral("Instrument plugin '%1' is not installed in this build").arg(instName)});
					}
					else if (const YAML::Node params = node["params"]; params && params.IsMap() && !validKeys->empty())
					{
						for (const auto& kv : params)
						{
							const QString k = QString::fromStdString(kv.first.as<std::string>(""));
							if (validKeys->count(k) == 0)
							{
								const QString hint = findClosestString(k, *validKeys);
								const auto mark = kv.first.Mark();
								QString msg = QStringLiteral("Unknown parameter '%1' for instrument '%2'")
									.arg(k, instName);
								if (!hint.isEmpty()) { msg += QStringLiteral(" (did you mean '%1'?)").arg(hint); }
								diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, trackFile,
									mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0, msg});
							}
						}
					}
				}
				if (node["eldata"]) { validateEldataNode(node["eldata"], trackFile); }
				if (node["fx_chain"]) { validateFxChainNode(node["fx_chain"], trackFile); }
			}
			catch (...) {}
		}
	}

	// Validate project-local presets/*.preset.yaml
	const QDir presetsDir(QDir(projectRoot).filePath(QStringLiteral("presets")));
	if (presetsDir.exists())
	{
		for (const QString& pf : presetsDir.entryList({QStringLiteral("*.preset.yaml"), QStringLiteral("*.yaml"), QStringLiteral("*.yml")},
			QDir::Files, QDir::Name))
		{
			const QString pFile = presetsDir.filePath(pf);
			if (!matchesFileFilter(pFile)) { continue; }
			try
			{
				const YAML::Node pNode = YAML::LoadFile(toStd(pFile));
				if (!pNode || !pNode.IsMap()) { continue; }
				if (pNode["instrument"])
				{
					const QString instName = QString::fromStdString(pNode["instrument"].as<std::string>(""));
					const auto validKeys = getInstrumentKeys(instName, pNode["plugin_key"]);
					if (!validKeys.has_value())
					{
						const auto mark = pNode["instrument"].Mark();
						diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, pFile,
							mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0,
							QStringLiteral("Instrument plugin '%1' in preset is not installed in this build").arg(instName)});
					}
					else if (const YAML::Node params = pNode["params"]; params && params.IsMap() && !validKeys->empty())
					{
						for (const auto& kv : params)
						{
							const QString k = QString::fromStdString(kv.first.as<std::string>(""));
							if (validKeys->count(k) == 0)
							{
								const QString hint = findClosestString(k, *validKeys);
								const auto mark = kv.first.Mark();
								QString msg = QStringLiteral("Unknown parameter '%1' for instrument '%2' in preset")
									.arg(k, instName);
								if (!hint.isEmpty()) { msg += QStringLiteral(" (did you mean '%1'?)").arg(hint); }
								diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, pFile,
									mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0, msg});
							}
						}
					}
				}
				if (pNode["eldata"]) { validateEldataNode(pNode["eldata"], pFile); }
				if (pNode["fx_chain"]) { validateFxChainNode(pNode["fx_chain"], pFile); }
			}
			catch (...) {}
		}
	}

	// Validate mixer channels' fx_chain
	const QDir mixerDir(QDir(projectRoot).filePath(QStringLiteral("mixer")));
	std::map<QString, std::vector<QString>> mixerFxNames; // channel key (idx & slug) -> ordered effect names
	if (mixerDir.exists())
	{
		for (const QString& mf : mixerDir.entryList({QStringLiteral("*.yaml"), QStringLiteral("*.yml")}, QDir::Files, QDir::Name))
		{
			const QString mFile = mixerDir.filePath(mf);
			try
			{
				const YAML::Node node = YAML::LoadFile(toStd(mFile));
				if (node && node.IsMap())
				{
					if (node["fx_chain"] && matchesFileFilter(mFile)) { validateFxChainNode(node["fx_chain"], mFile); }
					const int idx = node["index"] ? node["index"].as<int>(0) : 0;
					const QString name = node["name"] ? QString::fromStdString(node["name"].as<std::string>(""))
						: QFileInfo(mFile).completeBaseName();
					const QString slug = QStringLiteral("%1_%2")
						.arg(idx, 2, 10, QLatin1Char('0'))
						.arg(MusicalNotation::slugify(name, QStringLiteral("channel")));
					std::vector<QString> fxList;
					if (node["fx_chain"] && node["fx_chain"]["effects"] && node["fx_chain"]["effects"].IsSequence())
					{
						for (const auto& eNode : node["fx_chain"]["effects"])
						{
							if (eNode.IsMap() && eNode["name"])
							{
								fxList.push_back(QString::fromStdString(eNode["name"].as<std::string>("")));
							}
						}
					}
					mixerFxNames[QString::number(idx)] = fxList;
					mixerFxNames[slug.toLower()] = fxList;
					mixerFxNames[QFileInfo(mFile).completeBaseName().toLower()] = fxList;
				}
			}
			catch (...) {}
		}
	}

	// Validate plugin parameter names inside automation clip `targets:`
	if (tracksDir.exists())
	{
		std::map<QString, QString> trackInstrument;
		std::map<QString, std::vector<QString>> trackFxNames;
		for (const QString& sub : tracksDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
		{
			const QString trackFile = tracksDir.filePath(sub + QStringLiteral("/track.yaml"));
			if (!QFileInfo::exists(trackFile) || !matchesFileFilter(trackFile)) { continue; }
			try
			{
				const YAML::Node node = YAML::LoadFile(toStd(trackFile));
				if (!node || !node.IsMap()) { continue; }
				QString instName;
				if (node["instrument"])
				{
					instName = QString::fromStdString(node["instrument"].as<std::string>(""));
				}
				else if (node["preset"])
				{
					const QString pRef = QString::fromStdString(node["preset"].as<std::string>(""));
					const QString pPath = QFileInfo(pRef).isAbsolute() ? pRef : QDir(projectRoot).filePath(pRef);
					if (QFileInfo::exists(pPath))
					{
						const YAML::Node pNode = YAML::LoadFile(toStd(pPath));
						if (pNode && pNode["instrument"])
						{
							instName = QString::fromStdString(pNode["instrument"].as<std::string>(""));
						}
					}
				}
				if (instName.isEmpty()) { instName = QStringLiteral("tripleoscillator"); }
				trackInstrument[sub.toLower()] = instName;
				std::vector<QString> fxList;
				if (node["fx_chain"] && node["fx_chain"]["effects"] && node["fx_chain"]["effects"].IsSequence())
				{
					for (const auto& eNode : node["fx_chain"]["effects"])
					{
						if (eNode.IsMap() && eNode["name"])
						{
							fxList.push_back(QString::fromStdString(eNode["name"].as<std::string>("")));
						}
					}
				}
				trackFxNames[sub.toLower()] = fxList;
			}
			catch (...) {}
		}

		for (const QString& sub : tracksDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
		{
			const QDir clipsDir(tracksDir.filePath(sub + QStringLiteral("/clips")));
			if (!clipsDir.exists()) { continue; }
			for (const QString& cf : clipsDir.entryList({QStringLiteral("*.yaml"), QStringLiteral("*.yml")}, QDir::Files, QDir::Name))
			{
				const QString cPath = clipsDir.filePath(cf);
				if (!matchesFileFilter(cPath)) { continue; }
				try
				{
					const YAML::Node cNode = YAML::LoadFile(toStd(cPath));
					if (!cNode || !cNode.IsMap() || !cNode["targets"] || !cNode["targets"].IsSequence()) { continue; }
					for (const auto& tNode : cNode["targets"])
					{
						const QString target = QString::fromStdString(tNode.as<std::string>("")).trimmed();
						const QStringList parts = target.split(QLatin1Char('/'), Qt::SkipEmptyParts);
						const auto mark = tNode.Mark();
						if (parts.size() == 4 && parts[0] == QStringLiteral("tracks") && parts[2] == QStringLiteral("params"))
						{
							const auto it = trackInstrument.find(parts[1].toLower());
							if (it != trackInstrument.end())
							{
								const auto validKeys = getInstrumentKeys(it->second);
								if (validKeys.has_value() && !validKeys->empty() && validKeys->count(parts[3]) == 0)
								{
									const QString hint = findClosestString(parts[3], *validKeys);
									QString msg = QStringLiteral("Unknown instrument parameter '%1' in automation target '%2' (instrument '%3')")
										.arg(parts[3], target, it->second);
									if (!hint.isEmpty()) { msg += QStringLiteral(" (did you mean '%1'?)").arg(hint); }
									diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, cPath,
										mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0, msg});
								}
							}
						}
						else if (parts.size() == 5 && (parts[0] == QStringLiteral("tracks") || parts[0] == QStringLiteral("mixer"))
							&& parts[2] == QStringLiteral("fx"))
						{
							const QString pKey = parts[4];
							if (pKey == QStringLiteral("wet") || pKey == QStringLiteral("on") || pKey == QStringLiteral("autoquit"))
							{
								continue;
							}
							bool okIdx = false;
							const int fxIdx = parts[3].toInt(&okIdx);
							const auto& fxMap = (parts[0] == QStringLiteral("tracks")) ? trackFxNames : mixerFxNames;
							const auto fit = fxMap.find(parts[1].toLower());
							if (okIdx && fit != fxMap.end() && fxIdx >= 0 && static_cast<std::size_t>(fxIdx) < fit->second.size())
							{
								const QString& effName = fit->second[static_cast<std::size_t>(fxIdx)];
								const auto effInfo = getEffectInfo(effName);
								if (effInfo.has_value() && !effInfo->second.empty() && effInfo->second.count(pKey) == 0)
								{
									const QString hint = findClosestString(pKey, effInfo->second);
									QString msg = QStringLiteral("Unknown effect parameter '%1' in automation target '%2' (effect '%3')")
										.arg(pKey, target, effName);
									if (!hint.isEmpty()) { msg += QStringLiteral(" (did you mean '%1'?)").arg(hint); }
									diagnostics.push_back(YamlDiagnostic{YamlDiagnostic::Severity::Error, cPath,
										mark.line >= 0 ? mark.line + 1 : 0, mark.column >= 0 ? mark.column + 1 : 0, msg});
								}
							}
						}
					}
				}
				catch (...) {}
			}
		}
	}

	Engine::destroy();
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

QString CodepositorCli::formatGlobalHelp()
{
	QString out;
	QTextStream ts(&out);
	ts << "Codepositor " << LMMS_VERSION << " - Code-first music production CLI\n"
	   << "Copyright (c) " << LMMS_PROJECT_COPYRIGHT << "\n\n"
	   << "Usage: codepositor <command> [options...]\n\n";

	QString currentGroup;
	for (const auto& spec : commandRegistry())
	{
		const QString grp = QLatin1String(spec.group);
		if (grp != currentGroup)
		{
			if (!currentGroup.isEmpty()) { ts << "\n"; }
			ts << grp << ":\n";
			currentGroup = grp;
		}
		// Strip leading "codepositor " from synopsis for compact table alignment
		QString sig = QLatin1String(spec.synopsis);
		if (sig.startsWith(QStringLiteral("codepositor "))) { sig.remove(0, 12); }
		if (sig.size() > 36)
		{
			ts << "  " << sig << "\n"
			   << QString(39, QLatin1Char(' ')) << spec.summary << "\n";
		}
		else
		{
			ts << "  " << sig << QString(std::max(2, 37 - static_cast<int>(sig.size())), QLatin1Char(' '))
			   << spec.summary << "\n";
		}
	}

	ts << "\nGlobal Options:\n"
	   << "  --format <yaml|json>                 Output format (default: yaml)\n"
	   << "  --json                               Shorthand for --format json\n"
	   << "  --verbose                            Print internal LMMS/Qt/LV2/PERFLOG logs to stderr\n"
	   << "  -h, --help                           Show this help message and exit\n"
	   << "  --help-all, help --all               Show full help for all commands and options\n"
	   << "  -v, --version                        Show version information and exit\n";
	return out;
}

QString CodepositorCli::formatCommandHelp(const QString& cmdName)
{
	const CommandSpec* spec = findCommandSpec(cmdName);
	if (!spec) { return QString(); }
	return renderCommandSpecHelp(*spec);
}

QString CodepositorCli::formatAllHelp()
{
	QString out;
	QTextStream ts(&out);
	ts << "Codepositor " << LMMS_VERSION << " — Full CLI Reference\n\n";
	QString currentGroup;
	for (const auto& spec : commandRegistry())
	{
		const QString grp = QLatin1String(spec.group);
		if (grp != currentGroup)
		{
			ts << "## " << grp << "\n\n";
			currentGroup = grp;
		}
		ts << "### `" << spec.name << "`\n" << renderCommandSpecHelp(spec) << "\n";
	}
	ts << "## Global Options\n"
	   << "  --format <yaml|json>    Output format (default: yaml)\n"
	   << "  --json                  Shorthand for --format json\n"
	   << "  --verbose               Print internal LMMS/Qt/LV2/PERFLOG logs to stderr\n"
	   << "  -h, --help              Show help for a command\n"
	   << "  --help-all, help --all  Show full help for all commands\n"
	   << "  -v, --version           Show version information\n";
	return out;
}

void CodepositorCli::printHelp()
{
	QTextStream out(stdout);
	out << formatGlobalHelp();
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

	QStringList rawTokens;
	for (int i = 1; i < argc; ++i)
	{
		rawTokens.append(QString::fromLocal8Bit(argv[i]));
	}
	g_cliVerbose = takeFlag(rawTokens, QStringLiteral("--verbose"));
	qInstallMessageHandler(cliQtMessageHandler);

	if (rawTokens.isEmpty())
	{
		printHelp();
		return EXIT_SUCCESS;
	}

	const QString cmd = rawTokens.first();
	QStringList args = rawTokens.mid(1);
	normalizeEqualsFlags(args);

	if (cmd == QStringLiteral("--help-all"))
	{
		QTextStream out(stdout);
		out << formatAllHelp();
		return EXIT_SUCCESS;
	}
	if (cmd == QStringLiteral("-h") || cmd == QStringLiteral("--help") || cmd == QStringLiteral("help"))
	{
		if (takeFlag(args, QStringLiteral("--all")))
		{
			QTextStream out(stdout);
			out << formatAllHelp();
			return EXIT_SUCCESS;
		}
		if (!args.isEmpty())
		{
			if (printCommandHelp(args.first())) { return EXIT_SUCCESS; }
			QTextStream err(stderr);
			err << "Error: unknown command '" << args.first() << "' for 'help'. Run 'codepositor --help' for valid commands.\n";
			return EXIT_FAILURE;
		}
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
	if (cmd == QStringLiteral("schema")) { return cmdSchema(args); }
	if (cmd == QStringLiteral("theory")) { return cmdTheory(args); }
	if (cmd == QStringLiteral("groove")) { return cmdGroove(args); }
	if (cmd == QStringLiteral("pattern")) { return cmdPattern(args); }
	if (cmd == QStringLiteral("preset")) { return cmdPreset(args); }
	if (cmd == QStringLiteral("list-instruments")) { return cmdListPlugins(QStringLiteral("instrument"), args); }
	if (cmd == QStringLiteral("list-effects")) { return cmdListPlugins(QStringLiteral("effect"), args); }
	if (cmd == QStringLiteral("list-samples")) { return cmdListSamples(args); }
	if (cmd == QStringLiteral("list-targets")) { return cmdListTargets(args); }
	if (cmd == QStringLiteral("describe-plugin")) { return cmdDescribePlugin(args); }
	if (cmd == QStringLiteral("synth")) { return cmdSynth(args); }
	if (cmd == QStringLiteral("index")) { return cmdIndex(args); }
	if (cmd == QStringLiteral("search-assets")) { return cmdSearchAssets(args); }
	if (cmd == QStringLiteral("render")) { return cmdRender(args); }
	if (cmd == QStringLiteral("mix-report")) { return cmdMixReport(args); }
	if (cmd == QStringLiteral("analyze")) { return cmdAnalyze(args); }
	if (cmd == QStringLiteral("analyze-ref")) { return cmdAnalyzeRef(args); }
	if (cmd == QStringLiteral("match-assets")) { return cmdMatchAssets(args); }
	if (cmd == QStringLiteral("compare")) { return cmdCompare(args); }

	std::set<QString> cmdNames;
	for (const auto& spec : commandRegistry()) { cmdNames.insert(QLatin1String(spec.name)); }
	const QString hint = findClosestString(cmd, cmdNames);
	QTextStream err(stderr);
	err << "Error: unknown command '" << cmd << "'";
	if (!hint.isEmpty()) { err << " (did you mean '" << hint << "'?)"; }
	err << ". Run 'codepositor --help' for usage.\n";
	return EXIT_FAILURE;
}

int CodepositorCli::cmdOpen(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("open"));
		return EXIT_SUCCESS;
	}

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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("init"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const QString name = takeOptionValue(args, QStringLiteral("--name"), QStringLiteral("-n"));
	const QString tmpl = takeOptionValue(args, QStringLiteral("--template"), QStringLiteral("-t"));
	if (!rejectUnknownFlags(args, QStringLiteral("init"))) { return EXIT_FAILURE; }

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << formatCommandHelp(QStringLiteral("init"));
		return EXIT_FAILURE;
	}

	ConfigManager::inst()->loadConfigFile();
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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("import"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	if (!rejectUnknownFlags(args, QStringLiteral("import"))) { return EXIT_FAILURE; }
	if (args.size() < 2)
	{
		QTextStream err(stderr);
		err << formatCommandHelp(QStringLiteral("import"));
		return EXIT_FAILURE;
	}

	ConfigManager::inst()->loadConfigFile();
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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("import-midi"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const QString trackSlug = takeOptionValue(args, QStringLiteral("--track"), QStringLiteral("-t"));
	const QString projectPath = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));
	const QString clipNameOpt = takeOptionValue(args, QStringLiteral("--clip"), QStringLiteral("-c"));
	const QString midiTrackStr = takeOptionValue(args, QStringLiteral("--midi-track"));
	if (!rejectUnknownFlags(args, QStringLiteral("import-midi"))) { return EXIT_FAILURE; }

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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("validate"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const QString singleFile = takeOptionValue(args, QStringLiteral("--file"), QStringLiteral("-f"));
	const bool strict = takeFlag(args, QStringLiteral("--strict"));
	if (!rejectUnknownFlags(args, QStringLiteral("validate"))) { return EXIT_FAILURE; }
	const QString projectDir = args.isEmpty() ? QDir::currentPath() : args.first();

	ConfigManager::inst()->loadConfigFile();

	YamlCompileResult res = singleFile.isEmpty()
		? ProjectYamlFormat::compileProject(projectDir, false)
		: ProjectYamlFormat::compileFile(projectDir, singleFile);

	if (strict)
	{
		runStrictPluginValidation(res.projectRoot, res.diagnostics, singleFile);
		res.ok = !res.hasErrors();
	}

	YAML::Node out(YAML::NodeType::Map);
	out["ok"] = res.ok;
	if (strict) { out["strict"] = true; }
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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("inspect"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	if (!rejectUnknownFlags(args, QStringLiteral("inspect"))) { return EXIT_FAILURE; }
	const QString projectDir = args.isEmpty() ? QDir::currentPath() : args.first();

	const ProjectSummary summary = ProjectYamlFormat::inspectProject(projectDir);

	YAML::Node out(YAML::NodeType::Map);
	out["ok"] = summary.ok;
	out["name"] = toStd(summary.name);
	out["project_root"] = toStd(summary.projectRoot);
	out["bpm"] = summary.bpm;
	out["time_signature"] = toStd(QStringLiteral("%1/%2").arg(summary.timeSigNum).arg(summary.timeSigDen));
	if (!summary.keySignature.isEmpty()) { out["key"] = toStd(summary.keySignature); }
	out["master_volume"] = round4(summary.masterVolume);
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
		mn["volume"] = round4(m.volume);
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

int CodepositorCli::cmdSchema(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("schema"));
		return EXIT_SUCCESS;
	}

	if (!rejectUnknownFlags(args, QStringLiteral("schema"))) { return EXIT_FAILURE; }
	const QString topic = args.isEmpty() ? QStringLiteral("all") : args.first().trimmed().toLower();
	QTextStream out(stdout);

	const bool all = (topic == QStringLiteral("all"));
	bool matched = all;

	if (all || topic == QStringLiteral("project"))
	{
		matched = true;
		out << "# === project.yaml ===\n"
			<< "format_version: 1\n"
			<< "name: \"My Track\"\n"
			<< "bpm: 120                  # 1..999\n"
			<< "time_signature: \"4/4\"     # e.g. 4/4, 3/4, 6/8\n"
			<< "key: \"C major\"            # optional; enables scale warnings in validate\n"
			<< "master_volume: 100        # 0..200\n"
			<< "master_pitch: 0           # optional semitones (-12..+12)\n"
			<< "tracks:\n"
			<< "  - 01_keys               # ordered folder slugs under tracks/\n"
			<< "  - 02_drums\n\n";
	}

	if (all || topic == QStringLiteral("track"))
	{
		matched = true;
		out << "# === tracks/<slug>/track.yaml ===\n"
			<< "name: \"Warm Keys\"\n"
			<< "type: instrument          # instrument | sample | automation | pattern\n"
			<< "instrument: tripleoscillator # or use `preset: presets/my_patch.preset.yaml`\n"
			<< "vol: 70                   # 0..200\n"
			<< "pan: 0                    # -100..+100\n"
			<< "pitch: 0                  # cents (-100..+100)\n"
			<< "pitch_range: 1            # semitones for pitch-bend\n"
			<< "base_note: A3             # default A3; set C4 for audiofileprocessor drums!\n"
			<< "use_master_pitch: true    # set false on drums/percussion\n"
			<< "mixer_channel: 1          # index from mixer/*.yaml (0 = Master)\n"
			<< "muted: false\n"
			<< "solo: false\n"
			<< "params:                   # exact keys from `codepositor describe-plugin <name>`\n"
			<< "  wavetype0: 2            # 0=sine 1=tri 2=saw 3=sq 4=moogsaw 5=exp 6=noise 7=user\n"
			<< "  vol0: 55\n"
			<< "eldata:                   # built-in filter & envelopes\n"
			<< "  attrs:\n"
			<< "    fwet: 1               # 1 = filter enabled, 0 = bypassed\n"
			<< "    ftype: 0              # 0=LowPass 1=HiPass 2=BandPassCSG 3=BandPassCZPG 4=Notch 5=AllPass 6=Moog 7=2xLowPass\n"
			<< "    fcut: 2400            # cutoff Hz (1..14000)\n"
			<< "    fres: 0.7             # resonance Q (0.01..10)\n"
			<< "  children:\n"
			<< "    - tag: elvol          # also: elcut, elres\n"
			<< "      attrs: {amt: 1, att: 0.01, hold: 0, dec: 0.4, sustain: 0.6, rel: 0.35}\n"
			<< "fx_chain:                 # see `codepositor schema fx`\n"
			<< "  enabled: true\n"
			<< "  effects: []\n\n";
	}

	if (all || topic == QStringLiteral("clip"))
	{
		matched = true;
		out << "# === tracks/<slug>/clips/<clip>.yaml (MIDI) ===\n"
			<< "name: \"Main Progression\"\n"
			<< "kind: midi                # midi | automation | sample | pattern\n"
			<< "position: \"1:1\"           # 1-based bar:beat, bar:beat:16th, 4b, 1/8, or 96t\n"
			<< "length: \"4b\"              # bars (4b), fractions (1/4, 1/8., 1/8t), or ticks (48t)\n"
			<< "swing: 0.60               # optional declarative swing (0.50=straight .. 0.75=hard)\n"
			<< "swing_grid: \"1/8\"         # optional swing subdivision (1/8 or 1/16)\n"
			<< "humanize_timing_ms: 6     # optional deterministic timing jitter (+/- ms)\n"
			<< "humanize_vel: 8           # optional deterministic velocity jitter (+/- vel)\n"
			<< "humanize_seed: 42         # optional PRNG seed\n"
			<< "notes:\n"
			<< "  - {at: \"1:1\", note: C4, len: \"1/2\", vel: 95, pan: -10}\n"
			<< "  - at: \"1:3\"\n"
			<< "    note: G3\n"
			<< "    len: \"1/2\"\n"
			<< "    vel: 100\n"
			<< "    detune:               # optional per-note pitch-bend curve (offset from note start)\n"
			<< "      - {at: \"0\", semitones: 0}\n"
			<< "      - {at: \"1/4\", semitones: -2.0}\n\n"
			<< "# === Automation Clip ===\n"
			<< "name: \"Filter Sweep\"\n"
			<< "kind: automation\n"
			<< "position: \"1:1\"\n"
			<< "length: \"4b\"\n"
			<< "progression: linear       # discrete | linear | cubic\n"
			<< "targets:\n"
			<< "  - \"tracks/01_keys/eldata/fcut\"   # run `codepositor list-targets` for all valid paths\n"
			<< "  - \"mixer/1/sends/4\"              # numeric index alias, <index>_<slug(name)>, or mixer filename\n"
			<< "points:\n"
			<< "  - {at: \"1:1\", value: 400}\n"
			<< "  - {at: \"5:1\", value: 4200}\n\n";
	}

	if (all || topic == QStringLiteral("mixer"))
	{
		matched = true;
		out << "# === mixer/01_keys.yaml ===\n"
			<< "index: 1                  # 0 = Master; 1..64 = aux/bus channels\n"
			<< "name: \"Keys Bus\"\n"
			<< "volume: 0.9               # linear gain (0.0 .. 2.0)\n"
			<< "muted: false\n"
			<< "soloed: false\n"
			<< "fx_chain:                 # optional bus effects\n"
			<< "  enabled: true\n"
			<< "  effects:\n"
			<< "    - name: compressor\n"
			<< "      on: true\n"
			<< "      wet: 1.0\n"
			<< "      controls:\n"
			<< "        - tag: CompressorControls\n"
			<< "          attrs: {threshold: -14, ratio: 2.5, attack: 15, release: 120}\n"
			<< "sends:                    # route output to Master (0) and/or aux buses (no cycles!)\n"
			<< "  - {channel: 0, amount: 1.0}\n"
			<< "  - {channel: 4, amount: 0.35}\n\n";
	}

	if (all || topic == QStringLiteral("fx"))
	{
		matched = true;
		out << "# === fx_chain & Native Effect Control Tags ===\n"
			<< "# Run `codepositor describe-plugin <effect> --yaml-snippet` for exact params!\n"
			<< "fx_chain:\n"
			<< "  enabled: true\n"
			<< "  effects:\n"
			<< "    - name: reverbsc             # tag: ReverbSCControls (size, color, input_gain, output_gain)\n"
			<< "      on: true\n"
			<< "      wet: 0.30                  # -1.0 .. +1.0 (0 = 50/50 dry/wet, 1.0 = 100% wet)\n"
			<< "      controls:\n"
			<< "        - tag: ReverbSCControls\n"
			<< "          attrs: {size: 0.80, color: 6500, input_gain: 0, output_gain: 0}\n"
			<< "    - name: delay                # tag: Delay (DelayTimeSamples, LfoFrequency, LfoAmount, FeebackAmount, OutGain)\n"
			<< "      on: true\n"
			<< "      wet: 0.25\n"
			<< "      controls:\n"
			<< "        - tag: Delay\n"
			<< "          attrs: {DelayTimeSamples: 0.375, FeebackAmount: 0.35}  # note LMMS spelling without 'd'\n"
			<< "    - name: compressor           # tag: CompressorControls (Master Brickwall Limiter needs peakmode: 1, rms: 0!)\n"
			<< "      on: true\n"
			<< "      wet: 1.0\n"
			<< "      controls:\n"
			<< "        - tag: CompressorControls\n"
			<< "          attrs: {threshold: -1.5, ratio: 20, attack: 0.01, release: 60, knee: 0, limiter: 1, peakmode: 1, rms: 0, lookahead: 1, lookaheadLength: 5}\n"
			<< "    - name: waveshaper           # tag: waveshapercontrols (declarative curve: linear|softclip|tanh|tube|hardclip|foldback, drive: 0.5..10.0)\n"
			<< "      on: true\n"
			<< "      wet: 1.0\n"
			<< "      controls:\n"
			<< "        - tag: waveshapercontrols\n"
			<< "          attrs: {inputGain: 1.4, outputGain: 0.9, curve: tanh, drive: 3.5}\n"
			<< "    - name: stereoenhancer       # tag: stereoenhancercontrols (width: 0..180)\n"
			<< "      on: true\n"
			<< "      wet: 0.6\n"
			<< "      controls:\n"
			<< "        - tag: stereoenhancercontrols\n"
			<< "          attrs: {width: 55}\n"
			<< "# Other tags: eq -> Eq | bassbooster -> bassboostercontrols | amplifier -> AmplifierControls | ladspaeffect -> ladspacontrols\n\n";
	}

	if (all || topic == QStringLiteral("preset"))
	{
		matched = true;
		out << "# === presets/<name>.preset.yaml ===\n"
			<< "name: \"Warm Rhodes EP\"\n"
			<< "instrument: xpressive\n"
			<< "vol: 72\n"
			<< "params:\n"
			<< "  O1: \"sinew(t*f + 0.3*sinew(2*t*f)) * exp(-2.2*t)\"\n"
			<< "  O2: \"sinew(t*f*1.003 + 0.3*sinew(2*t*f)) * exp(-2.2*t)\"\n"
			<< "fx_chain:\n"
			<< "  enabled: true\n"
			<< "  effects: []\n";
	}

	if (!matched)
	{
		QTextStream err(stderr);
		err << "Error: unknown schema topic '" << topic
			<< "' (expected: project, track, clip, mixer, fx, preset).\n";
		return EXIT_FAILURE;
	}
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdTheory(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("theory"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const QString octaveOpt = takeOptionValue(args, QStringLiteral("--octave"), QStringLiteral("-o"));
	const QString inversionOpt = takeOptionValue(args, QStringLiteral("--inversion"), QStringLiteral("-i"));
	const QString rangeOpt = takeOptionValue(args, QStringLiteral("--range"), QStringLiteral("-r"));
	const bool voiceLeadFlag = takeFlag(args, QStringLiteral("--voice-lead"));
	const bool noVoiceLead = takeFlag(args, QStringLiteral("--no-voice-lead"));
	if (!rejectUnknownFlags(args, QStringLiteral("theory"))) { return EXIT_FAILURE; }

	if (args.size() < 2)
	{
		QTextStream err(stderr);
		err << "Usage:\n"
			<< "  codepositor theory scale \"<root> <scale>\" [--octave 3-5]\n"
			<< "  codepositor theory chord \"<symbol>\" [--octave 4] [--inversion 0]\n"
			<< "  codepositor theory progression \"<chords>\" [--voice-lead] [--range C3-G4]\n";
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
		const bool preferFlats = MusicalNotation::preferFlatsForScale(*spec);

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
		if (!spec->noteNames.isEmpty())
		{
			for (const QString& nm : spec->noteNames) { notesNode.push_back(toStd(nm)); }
		}
		else
		{
			const bool preferFlats = spec->rootName.contains(QLatin1Char('b'));
			for (int k : spec->midiNotes) { notesNode.push_back(toStd(MusicalNotation::formatNote(k, preferFlats))); }
		}
		out["notes"] = notesNode;
		writeOut(out, fmt);
		return EXIT_SUCCESS;
	}

	if (sub == QStringLiteral("progression"))
	{
		int minMidi = 48; // C3
		int maxMidi = 67; // G4
		if (!rangeOpt.isEmpty())
		{
			const QStringList rParts = rangeOpt.split(QLatin1Char('-'));
			if (rParts.size() == 2)
			{
				const auto lo = MusicalNotation::parseNote(rParts[0]);
				const auto hi = MusicalNotation::parseNote(rParts[1]);
				if (!lo.has_value() || !hi.has_value() || *hi <= *lo)
				{
					QTextStream err(stderr);
					err << "Error: invalid --range '" << rangeOpt << "' (expected e.g. C3-G4).\n";
					return EXIT_FAILURE;
				}
				minMidi = *lo;
				maxMidi = *hi;
			}
		}

		QString normalized = expr;
		normalized.replace(QLatin1Char(','), QLatin1Char(' '));
		normalized.replace(QLatin1Char('|'), QLatin1Char(' '));
		const QStringList symbols = normalized.split(QLatin1Char(' '), Qt::SkipEmptyParts);
		const bool doVoiceLead = !noVoiceLead || voiceLeadFlag;

		QString errMsg;
		const auto prog = MusicalNotation::voiceLeadProgression(symbols, minMidi, maxMidi, doVoiceLead, &errMsg);
		if (!errMsg.isEmpty() || prog.empty())
		{
			QTextStream err(stderr);
			err << "Error: " << (errMsg.isEmpty() ? QStringLiteral("Empty progression") : errMsg) << "\n";
			return EXIT_FAILURE;
		}

		YAML::Node out(YAML::NodeType::Map);
		out["voice_lead"] = doVoiceLead;
		out["range"] = toStd(MusicalNotation::formatNote(minMidi) + QLatin1Char('-') + MusicalNotation::formatNote(maxMidi));
		YAML::Node seq(YAML::NodeType::Sequence);
		for (const auto& c : prog)
		{
			YAML::Node cn(YAML::NodeType::Map);
			cn["symbol"] = toStd(c.symbol);
			cn["bass"] = toStd(c.bassNote);
			YAML::Node notesNode(YAML::NodeType::Sequence);
			notesNode.SetStyle(YAML::EmitterStyle::Flow);
			for (const QString& nm : c.noteNames) { notesNode.push_back(toStd(nm)); }
			cn["notes"] = notesNode;
			seq.push_back(cn);
		}
		out["chords"] = seq;
		writeOut(out, fmt);
		return EXIT_SUCCESS;
	}

	QTextStream err(stderr);
	err << "Error: unknown theory subcommand '" << sub << "' (expected 'scale', 'chord', or 'progression').\n";
	return EXIT_FAILURE;
}

int CodepositorCli::cmdGroove(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("groove"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const QString swingStr = takeOptionValue(args, QStringLiteral("--swing"));
	const QString gridStr = takeOptionValue(args, QStringLiteral("--grid"));
	const QString timingStr = takeOptionValue(args, QStringLiteral("--humanize-timing"));
	const QString velStr = takeOptionValue(args, QStringLiteral("--humanize-vel"));
	const QString bpmStr = takeOptionValue(args, QStringLiteral("--bpm"));
	const QString seedStr = takeOptionValue(args, QStringLiteral("--seed"));
	if (!rejectUnknownFlags(args, QStringLiteral("groove"))) { return EXIT_FAILURE; }

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor groove <clip.yaml> [--swing 0.62] [--grid 1/8] "
			<< "[--humanize-timing 8] [--humanize-vel 6] [--bpm 120] [--seed 42]\n";
		return EXIT_FAILURE;
	}

	const double swing = swingStr.isEmpty() ? 0.5 : swingStr.toDouble();
	const double timingMs = timingStr.isEmpty() ? 0.0 : timingStr.toDouble();
	const int velJitter = velStr.isEmpty() ? 0 : velStr.toInt();
	const double bpm = bpmStr.isEmpty() ? detectProjectBpmFromPath(args.first(), 120.0) : bpmStr.toDouble();
	const unsigned int seed = seedStr.isEmpty() ? 42u : seedStr.toUInt();

	int modified = 0;
	QString errMsg;
	if (!ProjectYamlFormat::applyGrooveToClipFile(
		args.first(), swing, timingMs, velJitter, bpm, gridStr, seed, &modified, &errMsg))
	{
		QTextStream err(stderr);
		err << "Error: " << errMsg << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["status"] = "ok";
	out["clip_file"] = toStd(args.first());
	out["bpm"] = round2(bpm);
	out["swing"] = round2(swing);
	out["humanize_timing_ms"] = round2(timingMs);
	out["humanize_vel"] = velJitter;
	out["notes_modified"] = modified;
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdPattern(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("pattern"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const QString genreFilter = takeOptionValue(args, QStringLiteral("--genre")).trimmed().toLower();
	const QString roleFilter = takeOptionValue(args, QStringLiteral("--role")).trimmed().toLower();
	const QString chordsStr = takeOptionValue(args, QStringLiteral("--chords"));
	const QString noteStr = takeOptionValue(args, QStringLiteral("--note"));
	const QString barsStr = takeOptionValue(args, QStringLiteral("--bars"));
	const QString bpcStr = takeOptionValue(args, QStringLiteral("--bars-per-chord"));
	const QString rateStr = takeOptionValue(args, QStringLiteral("--rate"));
	const QString dirStr = takeOptionValue(args, QStringLiteral("--direction"), QStringLiteral("-d")).toLower();
	const QString octStr = takeOptionValue(args, QStringLiteral("--octave"));
	const QString rangeStr = takeOptionValue(args, QStringLiteral("--range"));
	const QString velStr = takeOptionValue(args, QStringLiteral("--vel"));
	const QString accentStr = takeOptionValue(args, QStringLiteral("--accent"));
	const QString gateStr = takeOptionValue(args, QStringLiteral("--gate"));
	const QString swingStr = takeOptionValue(args, QStringLiteral("--swing"));
	const QString strumStr = takeOptionValue(args, QStringLiteral("--strum"));
	const bool glideFlag = takeFlag(args, QStringLiteral("--glide"));
	const QString glideSemiStr = takeOptionValue(args, QStringLiteral("--glide-semitones"));
	const QString targetStr = takeOptionValue(args, QStringLiteral("--target"));
	const QString depthStr = takeOptionValue(args, QStringLiteral("--depth"));
	const QString recoveryStr = takeOptionValue(args, QStringLiteral("--recovery"));
	const QString baseStr = takeOptionValue(args, QStringLiteral("--base"));
	const QString progStr = takeOptionValue(args, QStringLiteral("--progression")).trimmed().toLower();
	const bool dropGapFlag = takeFlag(args, QStringLiteral("--drop-gap"));
	const QString posStr = takeOptionValue(args, QStringLiteral("--position"));
	const QString nameStr = takeOptionValue(args, QStringLiteral("--name"));
	const QString seedStr = takeOptionValue(args, QStringLiteral("--seed"));
	const QString outPath = takeOptionValue(args, QStringLiteral("--output"), QStringLiteral("-o"));
	if (!rejectUnknownFlags(args, QStringLiteral("pattern"))) { return EXIT_FAILURE; }

	struct PatternCatalogEntry
	{
		const char* id;
		const char* genre;
		const char* role;
		const char* defaultRate;
		const char* description;
	};
	static const std::vector<PatternCatalogEntry> catalog = {
		{"general/chords", "general", "harmony", "1b", "Sustained or rhythmic voice-led chord progression (supports --strum)"},
		{"general/arp", "general", "melody", "1/16", "Arpeggiated voice-led chord pattern (up/down/updown/random)"},
		{"general/backbeat", "general", "drums", "1/4", "Snare/clap hits on beats 2 and 4"},
		{"general/hats-16th", "general", "drums", "1/16", "16th-note (or --rate) hi-hat groove with accents"},
		{"electronic/four-on-the-floor", "electronic", "drums", "1/4", "Quarter-note kick pattern on beats 1, 2, 3, 4"},
		{"electronic/rolling-bass", "electronic", "bass", "1/16", "Root-note driving bassline across chord progression"},
		{"electronic/offbeat-hats", "electronic", "drums", "1/4", "House/EDM open hi-hat hits on offbeats (1:1.5, 1:2.5, 1:3.5, 1:4.5)"},
		{"electronic/buildup-roll", "electronic", "drums", "1/4", "Accelerating 1/4->1/8->1/16->1/32 drum roll with crescendo & optional --drop-gap"},
		{"electronic/sidechain-pump", "electronic", "automation", "1/4", "Rhythmic ducking automation clip (kind: automation) for sidechain pumping"},
		{"hiphop/boom-bap-kick", "hiphop", "drums", "1/16", "Syncopated 2-bar boom-bap kick pattern with pickups & default swing"},
		{"hiphop/trap-hats", "hiphop", "drums", "1/8", "Trap hi-hat groove with deterministic 1/32 rolls & triplets"},
		{"hiphop/808-bass", "hiphop", "bass", "1/8", "Root-note 808 sub bassline with optional --glide pitch bends"},
		{"phonk/cowbell-groove", "phonk", "melody", "1/16", "Syncopated 3-3-2 tresillo cowbell lead groove over chords or key"}
	};

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << formatCommandHelp(QStringLiteral("pattern"));
		return EXIT_FAILURE;
	}

	const QString ptype = args.first().trimmed().toLower();
	if (ptype == QStringLiteral("list"))
	{
		YAML::Node out(YAML::NodeType::Map);
		YAML::Node seq(YAML::NodeType::Sequence);
		for (const auto& entry : catalog)
		{
			if (!genreFilter.isEmpty() && genreFilter != QLatin1String(entry.genre)) { continue; }
			if (!roleFilter.isEmpty() && roleFilter != QLatin1String(entry.role)) { continue; }
			YAML::Node item(YAML::NodeType::Map);
			item["id"] = entry.id;
			item["genre"] = entry.genre;
			item["role"] = entry.role;
			item["default_rate"] = entry.defaultRate;
			item["description"] = entry.description;
			seq.push_back(item);
		}
		out["count"] = static_cast<int>(seq.size());
		out["patterns"] = seq;
		writeOut(out, fmt);
		return EXIT_SUCCESS;
	}

	std::set<QString> validPatterns;
	QString suffixHint;
	for (const auto& entry : catalog)
	{
		const QString id = QLatin1String(entry.id);
		validPatterns.insert(id);
		if (id.endsWith(QLatin1Char('/') + ptype)) { suffixHint = id; }
	}
	if (validPatterns.count(ptype) == 0)
	{
		const QString hint = !suffixHint.isEmpty() ? suffixHint : findClosestString(ptype, validPatterns);
		QTextStream err(stderr);
		err << "Error: unknown pattern '" << ptype << "'";
		if (!hint.isEmpty()) { err << " (did you mean '" << hint << "'?)"; }
		err << ". Run 'codepositor pattern list' to view all <genre>/<name> patterns.\n";
		return EXIT_FAILURE;
	}

	const TimeSig sig(4, 4);
	const QStringList chordSyms = chordsStr.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
	const int baseVel = std::clamp(velStr.isEmpty() ? 95 : velStr.toInt(), 1, 200);
	const bool accentExplicit = !accentStr.isEmpty();
	const int accentVel = std::clamp(accentExplicit ? accentStr.toInt() : (baseVel + 15), 1, 200);
	const double gate = std::clamp(gateStr.isEmpty() ? 0.85 : gateStr.toDouble(), 0.1, 1.0);
	const double defaultSwing = (ptype == QStringLiteral("hiphop/boom-bap-kick")) ? 0.58 : 0.50;
	const double swing = std::clamp(swingStr.isEmpty() ? defaultSwing : swingStr.toDouble(), 0.5, 0.75);
	const int strumTicks = strumStr.isEmpty() ? 0 : std::clamp(strumStr.toInt(), -24, 24);
	const bool enableGlide = glideFlag || !glideSemiStr.isEmpty();
	const double glideSemitones = glideSemiStr.isEmpty() ? 12.0 : std::clamp(glideSemiStr.toDouble(), -24.0, 24.0);
	const QString clipPos = posStr.isEmpty() ? QStringLiteral("1:1") : posStr;
	const QString clipName = nameStr.isEmpty() ? ptype : nameStr;
	uint32_t rng = seedStr.isEmpty() ? 42u : seedStr.toUInt();
	auto nextRand = [&]() -> uint32_t
	{
		uint32_t x = rng ? rng : 0x9E3779B9u;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		rng = x;
		return x;
	};

	const int barsPerChord = bpcStr.isEmpty() ? 0 : std::max(1, bpcStr.toInt());
	int totalBars = 4;
	if (!barsStr.isEmpty())
	{
		totalBars = std::max(1, barsStr.toInt());
	}
	else if (!chordSyms.isEmpty())
	{
		totalBars = static_cast<int>(chordSyms.size()) * std::max(1, barsPerChord);
	}
	const tick_t totalTicks = static_cast<tick_t>(totalBars) * DefaultTicksPerBar;

	// Parse chord progression if provided
	std::vector<VoiceLedChord> prog;
	if (!chordSyms.isEmpty())
	{
		int minMidi = 48;
		int maxMidi = 67;
		if (!rangeStr.isEmpty())
		{
			const QStringList rp = rangeStr.split(QLatin1Char('-'));
			if (rp.size() == 2)
			{
				minMidi = MusicalNotation::parseNote(rp[0]).value_or(48);
				maxMidi = MusicalNotation::parseNote(rp[1]).value_or(67);
			}
		}
		else if (!octStr.isEmpty())
		{
			const int oct = std::clamp(octStr.toInt(), 0, 7);
			minMidi = (oct + 1) * 12;
			maxMidi = minMidi + 19;
		}
		QString errMsg;
		prog = MusicalNotation::voiceLeadProgression(chordSyms, minMidi, maxMidi, true, &errMsg);
		if (!errMsg.isEmpty())
		{
			QTextStream err(stderr);
			err << "Error: " << errMsg << "\n";
			return EXIT_FAILURE;
		}
	}

	const bool useFlats = chordsStr.contains(QLatin1Char('b')) || chordsStr.contains(QStringLiteral("Cm"))
		|| chordsStr.contains(QStringLiteral("Fm")) || chordsStr.contains(QStringLiteral("Gm"))
		|| chordsStr.contains(QStringLiteral("Dm"));

	auto chordIndexAtTick = [&](tick_t t) -> std::size_t
	{
		if (prog.empty()) { return 0; }
		const tick_t spanTicks = (barsPerChord > 0)
			? static_cast<tick_t>(barsPerChord) * DefaultTicksPerBar
			: std::max<tick_t>(DefaultTicksPerBar / 4, totalTicks / static_cast<tick_t>(prog.size()));
		return static_cast<std::size_t>((t / spanTicks) % static_cast<tick_t>(prog.size()));
	};

	auto swingShift = [&](tick_t pos, tick_t stepTicks) -> tick_t
	{
		if (swing <= 0.5001 || stepTicks <= 0) { return pos; }
		const tick_t pair = stepTicks * 2;
		const tick_t rem = pos % pair;
		if (std::abs(rem - stepTicks) <= 2)
		{
			return pos + static_cast<tick_t>(std::llround((swing - 0.5) * static_cast<double>(pair)));
		}
		return pos;
	};

	struct GenNote
	{
		tick_t pos;
		int midi;
		tick_t len;
		int vel;
		std::vector<std::pair<tick_t, double>> detune;
	};
	std::vector<GenNote> generated;

	if (ptype == QStringLiteral("electronic/rolling-bass"))
	{
		const tick_t step = MusicalNotation::parseDuration(
			rateStr.isEmpty() ? QStringLiteral("1/16") : rateStr, sig).value_or(12);
		const tick_t dur = std::max<tick_t>(3, static_cast<tick_t>(std::llround(step * gate)));
		const int bassOct = octStr.isEmpty() ? 2 : std::clamp(octStr.toInt(), 0, 6);
		const int defaultKey = MusicalNotation::parseNote(noteStr.isEmpty() ? QStringLiteral("C2") : noteStr).value_or(36);

		for (tick_t t = 0; t < totalTicks; t += step)
		{
			int key = defaultKey;
			if (!prog.empty())
			{
				const auto& ch = prog[chordIndexAtTick(t)];
				const int parsedBass = MusicalNotation::parseNote(ch.bassNote).value_or(defaultKey);
				const int pc = ((parsedBass % 12) + 12) % 12;
				key = (bassOct + 1) * 12 + pc;
				if (key > (bassOct + 1) * 12 + 7 && bassOct > 1) { key -= 12; }
			}
			const tick_t inBar = t % DefaultTicksPerBar;
			const int vel = (inBar == 0 || inBar == DefaultTicksPerBar / 2) ? accentVel
				: ((inBar % (DefaultTicksPerBar / 4)) == 0 ? baseVel : std::max(1, baseVel - 12));
			generated.push_back({swingShift(t, step), key, dur, vel, {}});
		}
	}
	else if (ptype == QStringLiteral("general/arp"))
	{
		const tick_t step = MusicalNotation::parseDuration(
			rateStr.isEmpty() ? QStringLiteral("1/16") : rateStr, sig).value_or(12);
		const tick_t dur = std::max<tick_t>(3, static_cast<tick_t>(std::llround(step * gate)));
		const QString dir = dirStr.isEmpty() ? QStringLiteral("up") : dirStr;
		const std::vector<int> fallbackNotes = {60, 63, 67, 70};

		int stepIdx = 0;
		for (tick_t t = 0; t < totalTicks; t += step, ++stepIdx)
		{
			std::vector<int> pool = prog.empty() ? fallbackNotes : prog[chordIndexAtTick(t)].midiNotes;
			if (pool.empty()) { pool = fallbackNotes; }
			std::sort(pool.begin(), pool.end());

			int key = pool[0];
			const std::size_t n = pool.size();
			if (dir == QStringLiteral("down"))
			{
				key = pool[n - 1 - (static_cast<std::size_t>(stepIdx) % n)];
			}
			else if (dir == QStringLiteral("updown") && n > 1)
			{
				const std::size_t cycle = 2 * n - 2;
				const std::size_t posInCycle = static_cast<std::size_t>(stepIdx) % cycle;
				key = (posInCycle < n) ? pool[posInCycle] : pool[cycle - posInCycle];
			}
			else if (dir == QStringLiteral("random"))
			{
				key = pool[static_cast<std::size_t>(nextRand()) % n];
			}
			else
			{
				key = pool[static_cast<std::size_t>(stepIdx) % n];
			}

			const int vel = ((t % (DefaultTicksPerBar / 4)) == 0) ? accentVel : baseVel;
			generated.push_back({swingShift(t, step), key, dur, vel, {}});
		}
	}
	else if (ptype == QStringLiteral("general/chords"))
	{
		const tick_t step = rateStr.isEmpty()
			? (barsPerChord > 0
				? static_cast<tick_t>(barsPerChord) * DefaultTicksPerBar
				: (prog.empty() ? DefaultTicksPerBar : std::max<tick_t>(DefaultTicksPerBar / 4, totalTicks / static_cast<tick_t>(prog.size()))))
			: MusicalNotation::parseDuration(rateStr, sig).value_or(DefaultTicksPerBar);
		const tick_t dur = std::max<tick_t>(6, static_cast<tick_t>(std::llround(step * gate)));
		const std::vector<int> fallbackChord = {60, 63, 67};

		for (tick_t t = 0; t < totalTicks; t += step)
		{
			std::vector<int> notes = prog.empty() ? fallbackChord : prog[chordIndexAtTick(t)].midiNotes;
			std::sort(notes.begin(), notes.end());
			if (strumTicks < 0) { std::reverse(notes.begin(), notes.end()); }
			const int vel = (accentExplicit && (t % DefaultTicksPerBar) == 0) ? accentVel : baseVel;
			const int absStrum = std::abs(strumTicks);
			for (std::size_t vi = 0; vi < notes.size(); ++vi)
			{
				const tick_t offset = static_cast<tick_t>(vi) * absStrum;
				const tick_t notePos = t + offset;
				const tick_t noteDur = std::max<tick_t>(6, dur - offset);
				generated.push_back({notePos, notes[vi], noteDur, vel, {}});
			}
		}
	}
	else if (ptype == QStringLiteral("electronic/four-on-the-floor"))
	{
		const int key = MusicalNotation::parseNote(noteStr.isEmpty() ? QStringLiteral("C4") : noteStr).value_or(60);
		const tick_t beat = DefaultTicksPerBar / 4;
		const tick_t dur = std::max<tick_t>(6, static_cast<tick_t>(std::llround(beat * 0.5)));
		for (tick_t t = 0; t < totalTicks; t += beat)
		{
			const int vel = ((t % DefaultTicksPerBar) == 0) ? accentVel : baseVel;
			generated.push_back({t, key, dur, vel, {}});
		}
	}
	else if (ptype == QStringLiteral("general/backbeat"))
	{
		const int key = MusicalNotation::parseNote(noteStr.isEmpty() ? QStringLiteral("C4") : noteStr).value_or(60);
		const tick_t beat = DefaultTicksPerBar / 4;
		const tick_t dur = std::max<tick_t>(6, static_cast<tick_t>(std::llround(beat * 0.5)));
		for (int bar = 0; bar < totalBars; ++bar)
		{
			const tick_t barStart = static_cast<tick_t>(bar) * DefaultTicksPerBar;
			generated.push_back({barStart + beat, key, dur, accentVel, {}});
			generated.push_back({barStart + beat * 3, key, dur, baseVel, {}});
		}
	}
	else if (ptype == QStringLiteral("general/hats-16th"))
	{
		const int key = MusicalNotation::parseNote(noteStr.isEmpty() ? QStringLiteral("C4") : noteStr).value_or(60);
		const tick_t step = MusicalNotation::parseDuration(
			rateStr.isEmpty() ? QStringLiteral("1/16") : rateStr, sig).value_or(12);
		const tick_t dur = std::max<tick_t>(3, static_cast<tick_t>(std::llround(step * gate)));
		for (tick_t t = 0; t < totalTicks; t += step)
		{
			const tick_t inBeat = t % (DefaultTicksPerBar / 4);
			int vel = baseVel;
			if (inBeat == 0) { vel = accentVel; }
			else if (inBeat == DefaultTicksPerBar / 8) { vel = std::max(1, baseVel - 10); }
			else { vel = std::max(1, baseVel - 25); }
			generated.push_back({swingShift(t, step), key, dur, vel, {}});
		}
	}
	else if (ptype == QStringLiteral("hiphop/boom-bap-kick"))
	{
		const int key = MusicalNotation::parseNote(noteStr.isEmpty() ? QStringLiteral("C4") : noteStr).value_or(60);
		const tick_t sixteenth = DefaultTicksPerBar / 16; // 12 ticks
		const tick_t dur = std::max<tick_t>(6, static_cast<tick_t>(std::llround(sixteenth * 2.0)));
		// Classic 2-bar syncopated boom-bap kick skeleton (16th-note indices per bar, velocity delta)
		const std::vector<std::pair<int, int>> barA = {{0, 12}, {7, -6}, {10, 4}};
		const std::vector<std::pair<int, int>> barB = {{0, 12}, {6, -10}, {10, 4}, {15, -18}};
		for (int bar = 0; bar < totalBars; ++bar)
		{
			const tick_t barStart = static_cast<tick_t>(bar) * DefaultTicksPerBar;
			const auto& hits = (bar % 2 == 0) ? barA : barB;
			for (const auto& [step16, velDelta] : hits)
			{
				const tick_t rawPos = barStart + static_cast<tick_t>(step16) * sixteenth;
				const tick_t pos = swingShift(rawPos, sixteenth);
				const int vel = (step16 == 0)
					? accentVel
					: std::clamp(baseVel + velDelta, 1, 200);
				generated.push_back({pos, key, dur, vel, {}});
			}
		}
	}
	else if (ptype == QStringLiteral("hiphop/trap-hats"))
	{
		const int key = MusicalNotation::parseNote(noteStr.isEmpty() ? QStringLiteral("C4") : noteStr).value_or(60);
		const tick_t eighth = DefaultTicksPerBar / 8;    // 24 ticks
		const tick_t thirtySecond = DefaultTicksPerBar / 32; // 6 ticks
		const tick_t triplet16 = DefaultTicksPerBar / 24; // 8 ticks
		for (int bar = 0; bar < totalBars; ++bar)
		{
			const tick_t barStart = static_cast<tick_t>(bar) * DefaultTicksPerBar;
			for (int step8 = 0; step8 < 8; ++step8)
			{
				const tick_t slotStart = barStart + static_cast<tick_t>(step8) * eighth;
				const bool isRollSlot = (step8 == 7) || ((bar % 2 == 1) && step8 == 3);
				if (isRollSlot)
				{
					const bool useTriplet = (nextRand() % 2 == 0);
					const tick_t subStep = useTriplet ? triplet16 : thirtySecond;
					const int count = useTriplet ? 3 : 4;
					for (int r = 0; r < count; ++r)
					{
						const int vel = std::clamp(baseVel - 22 + r * 7, 1, 200);
						generated.push_back({slotStart + static_cast<tick_t>(r) * subStep, key,
							std::max<tick_t>(3, subStep - 1), vel, {}});
					}
				}
				else
				{
					const int vel = (step8 % 2 == 0) ? accentVel : std::max(1, baseVel - 16);
					generated.push_back({swingShift(slotStart, eighth), key,
						std::max<tick_t>(4, static_cast<tick_t>(std::llround(eighth * gate))), vel, {}});
				}
			}
		}
	}
	else if (ptype == QStringLiteral("electronic/sidechain-pump"))
	{
		if (targetStr.trimmed().isEmpty())
		{
			QTextStream err(stderr);
			err << "Error: electronic/sidechain-pump requires --target <semantic-path> "
				<< "(e.g. --target mixer/02_808_bass_bus/volume)\n";
			return EXIT_FAILURE;
		}
		const tick_t step = std::max<tick_t>(12,
			MusicalNotation::parseDuration(rateStr.isEmpty() ? QStringLiteral("1/4") : rateStr, sig).value_or(48));
		const double depth = std::clamp(depthStr.isEmpty() ? 0.45 : depthStr.toDouble(), 0.0, 1.0);
		const double recovery = std::clamp(recoveryStr.isEmpty() ? 0.75 : recoveryStr.toDouble(), 0.1, 1.0);
		const double baseVal = baseStr.isEmpty() ? 1.0 : baseStr.toDouble();
		const double duckVal = baseVal * (1.0 - depth);
		const QString progression = (progStr == QStringLiteral("linear") || progStr == QStringLiteral("discrete"))
			? progStr : QStringLiteral("cubic");

		YAML::Node clip(YAML::NodeType::Map);
		clip["name"] = toStd(clipName);
		clip["kind"] = "automation";
		clip["position"] = toStd(clipPos);
		clip["length"] = toStd(QStringLiteral("%1b").arg(totalBars));
		clip["progression"] = toStd(progression);

		YAML::Node targets(YAML::NodeType::Sequence);
		targets.push_back(toStd(targetStr.trimmed()));
		clip["targets"] = targets;

		YAML::Node pts(YAML::NodeType::Sequence);
		auto addPoint = [&](tick_t tickPos, double val)
		{
			YAML::Node pt(YAML::NodeType::Map);
			pt.SetStyle(YAML::EmitterStyle::Flow);
			pt["at"] = toStd(MusicalNotation::formatPosition(tickPos, sig));
			pt["value"] = round4(val);
			pts.push_back(pt);
		};

		const tick_t recTicks = std::clamp<tick_t>(
			static_cast<tick_t>(std::llround(step * recovery)), 3, std::max<tick_t>(3, step - 3));
		for (tick_t t = 0; t < totalTicks; t += step)
		{
			addPoint(t, duckVal);
			if (t + recTicks < totalTicks)
			{
				addPoint(t + recTicks, baseVal);
			}
			// Hold resting value until right before the next ducking transient
			if (t + step < totalTicks && recTicks < step - 3)
			{
				addPoint(t + step - 2, baseVal);
			}
		}
		clip["points"] = pts;

		if (!outPath.isEmpty())
		{
			QDir().mkpath(QFileInfo(outPath).absolutePath());
			QFile f(outPath);
			if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
			{
				QTextStream err(stderr);
				err << "Error: cannot write pattern clip to " << outPath << "\n";
				return EXIT_FAILURE;
			}
			f.write(ProjectYamlFormat::serializeOutput(clip, OutputFormat::Yaml).toUtf8());
			f.close();

			YAML::Node res(YAML::NodeType::Map);
			res["status"] = "ok";
			res["pattern"] = toStd(ptype);
			res["kind"] = "automation";
			res["target"] = toStd(targetStr.trimmed());
			res["output"] = toStd(outPath);
			res["bars"] = totalBars;
			res["points"] = static_cast<int>(pts.size());
			writeOut(res, fmt);
			return EXIT_SUCCESS;
		}
		writeOut(clip, fmt);
		return EXIT_SUCCESS;
	}
	else if (ptype == QStringLiteral("electronic/offbeat-hats"))
	{
		const int key = MusicalNotation::parseNote(noteStr.isEmpty() ? QStringLiteral("C4") : noteStr).value_or(60);
		const tick_t beat = DefaultTicksPerBar / 4; // 48 ticks
		const tick_t halfBeat = beat / 2;           // 24 ticks
		const tick_t dur = std::max<tick_t>(6, static_cast<tick_t>(std::llround(halfBeat * gate)));
		for (tick_t t = halfBeat; t < totalTicks; t += beat)
		{
			const tick_t inBar = t % DefaultTicksPerBar;
			const int vel = (inBar == halfBeat || inBar == beat * 2 + halfBeat) ? accentVel : baseVel;
			generated.push_back({swingShift(t, halfBeat), key, dur, vel, {}});
		}
	}
	else if (ptype == QStringLiteral("electronic/buildup-roll"))
	{
		const int key = MusicalNotation::parseNote(noteStr.isEmpty() ? QStringLiteral("C4") : noteStr).value_or(60);
		const tick_t beat = DefaultTicksPerBar / 4; // 48 ticks
		const tick_t endLimit = dropGapFlag ? std::max<tick_t>(0, totalTicks - beat) : totalTicks;
		const int startVel = std::max(1, baseVel - 35);
		tick_t t = 0;
		while (t < endLimit)
		{
			const double frac = totalTicks > 0 ? static_cast<double>(t) / static_cast<double>(totalTicks) : 0.0;
			tick_t step = beat; // 1/4
			if (totalBars == 1)
			{
				if (frac < 0.5) { step = DefaultTicksPerBar / 8; }
				else if (frac < 0.75) { step = DefaultTicksPerBar / 16; }
				else { step = DefaultTicksPerBar / 32; }
			}
			else if (totalBars == 2)
			{
				if (frac < 0.5) { step = DefaultTicksPerBar / 8; }
				else if (frac < 0.75) { step = DefaultTicksPerBar / 16; }
				else { step = DefaultTicksPerBar / 32; }
			}
			else
			{
				if (frac < 0.25) { step = DefaultTicksPerBar / 4; }
				else if (frac < 0.50) { step = DefaultTicksPerBar / 8; }
				else if (frac < 0.75) { step = DefaultTicksPerBar / 16; }
				else { step = DefaultTicksPerBar / 32; }
			}
			const tick_t dur = std::max<tick_t>(3, static_cast<tick_t>(std::llround(step * std::min(gate, 0.8))));
			const int vel = std::clamp(
				static_cast<int>(std::lround(startVel + frac * (accentVel - startVel))), 1, 200);
			generated.push_back({t, key, dur, vel, {}});
			t += step;
		}
	}
	else if (ptype == QStringLiteral("phonk/cowbell-groove"))
	{
		const int leadOct = octStr.isEmpty() ? 4 : std::clamp(octStr.toInt(), 2, 7);
		const int defaultKey = MusicalNotation::parseNote(noteStr.isEmpty() ? QStringLiteral("G#4") : noteStr).value_or(68);
		const tick_t sixteenth = DefaultTicksPerBar / 16; // 12 ticks
		// Classic 3-3-2 tresillo cowbell syncopation per half-bar: (16th offset, length in 16ths, chordToneIdx, accent)
		struct CowbellHit { int step16; int len16; int toneIdx; bool accent; };
		const std::vector<CowbellHit> barHits = {
			{0, 3, 0, true},  {3, 3, 2, false}, {6, 2, 1, false},
			{8, 3, 0, true},  {11, 3, 2, false}, {14, 2, 0, false}
		};
		for (int bar = 0; bar < totalBars; ++bar)
		{
			const tick_t barStart = static_cast<tick_t>(bar) * DefaultTicksPerBar;
			for (const auto& h : barHits)
			{
				const tick_t pos = barStart + static_cast<tick_t>(h.step16) * sixteenth;
				const tick_t dur = std::max<tick_t>(6, static_cast<tick_t>(std::llround(h.len16 * sixteenth * gate)));
				int key = defaultKey;
				if (!prog.empty())
				{
					const auto& notes = prog[chordIndexAtTick(pos)].midiNotes;
					if (!notes.empty())
					{
						const int picked = notes[static_cast<std::size_t>(h.toneIdx) % notes.size()];
						const int pc = ((picked % 12) + 12) % 12;
						key = (leadOct + 1) * 12 + pc;
					}
				}
				const int vel = h.accent ? accentVel : baseVel;
				generated.push_back({swingShift(pos, sixteenth), key, dur, vel, {}});
			}
		}
	}
	else if (ptype == QStringLiteral("hiphop/808-bass"))
	{
		const int bassOct = octStr.isEmpty() ? 1 : std::clamp(octStr.toInt(), 0, 5);
		const int defaultKey = MusicalNotation::parseNote(noteStr.isEmpty() ? QStringLiteral("C1") : noteStr).value_or(24);
		const tick_t sixteenth = DefaultTicksPerBar / 16; // 12 ticks
		// Classic 2-bar 808 rhythmic hits: (16th offset, length in 16ths)
		const std::vector<std::pair<int, int>> barA = {{0, 10}, {10, 6}};
		const std::vector<std::pair<int, int>> barB = {{0, 6}, {6, 4}, {10, 6}};
		for (int bar = 0; bar < totalBars; ++bar)
		{
			const tick_t barStart = static_cast<tick_t>(bar) * DefaultTicksPerBar;
			const auto& hits = (bar % 2 == 0) ? barA : barB;
			for (std::size_t hi = 0; hi < hits.size(); ++hi)
			{
				const tick_t pos = barStart + static_cast<tick_t>(hits[hi].first) * sixteenth;
				const tick_t rawLen = static_cast<tick_t>(hits[hi].second) * sixteenth;
				const tick_t dur = std::max<tick_t>(12, static_cast<tick_t>(std::llround(rawLen * gate)));
				int key = defaultKey;
				if (!prog.empty())
				{
					const auto& ch = prog[chordIndexAtTick(pos)];
					const int parsedBass = MusicalNotation::parseNote(ch.bassNote).value_or(defaultKey);
					const int pc = ((parsedBass % 12) + 12) % 12;
					key = (bassOct + 1) * 12 + pc;
				}
				const int vel = (hi == 0) ? accentVel : baseVel;
				std::vector<std::pair<tick_t, double>> detune;
				if (enableGlide && (bar % 2 == 1) && (hi + 1 == hits.size()) && dur >= 24)
				{
					detune.push_back({0, 0.0});
					detune.push_back({dur / 2, 0.0});
					detune.push_back({dur - 6, glideSemitones});
				}
				generated.push_back({pos, key, dur, vel, std::move(detune)});
			}
		}
	}

	YAML::Node clip(YAML::NodeType::Map);
	clip["name"] = toStd(clipName);
	clip["kind"] = "midi";
	clip["position"] = toStd(clipPos);
	clip["length"] = toStd(QStringLiteral("%1b").arg(totalBars));
	YAML::Node notesSeq(YAML::NodeType::Sequence);
	for (const auto& n : generated)
	{
		YAML::Node nn(YAML::NodeType::Map);
		if (n.detune.empty()) { nn.SetStyle(YAML::EmitterStyle::Flow); }
		nn["at"] = toStd(MusicalNotation::formatPosition(n.pos, sig));
		nn["note"] = toStd(MusicalNotation::formatNote(n.midi, useFlats));
		nn["len"] = toStd(MusicalNotation::formatDuration(n.len, sig));
		nn["vel"] = n.vel;
		if (!n.detune.empty())
		{
			YAML::Node dSeq(YAML::NodeType::Sequence);
			for (const auto& [dt, semi] : n.detune)
			{
				YAML::Node pt(YAML::NodeType::Map);
				pt.SetStyle(YAML::EmitterStyle::Flow);
				pt["at"] = toStd(dt == 0 ? QStringLiteral("0") : MusicalNotation::formatDuration(dt, sig));
				pt["semitones"] = round2(semi);
				dSeq.push_back(pt);
			}
			nn["detune"] = dSeq;
		}
		notesSeq.push_back(nn);
	}
	clip["notes"] = notesSeq;

	if (!outPath.isEmpty())
	{
		QFileInfo fi(outPath);
		QDir().mkpath(fi.absolutePath());
		QFile f(outPath);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
		{
			QTextStream err(stderr);
			err << "Error: failed to open '" << outPath << "' for writing\n";
			return EXIT_FAILURE;
		}
		f.write(ProjectYamlFormat::serializeOutput(clip, OutputFormat::Yaml).toUtf8());
		f.close();

		YAML::Node res(YAML::NodeType::Map);
		res["status"] = "ok";
		res["pattern"] = toStd(ptype);
		res["output"] = toStd(outPath);
		res["bars"] = totalBars;
		res["notes"] = static_cast<int>(generated.size());
		writeOut(res, fmt);
		return EXIT_SUCCESS;
	}

	writeOut(clip, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdPreset(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("preset"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const bool installGlobal = takeFlag(args, QStringLiteral("--global"), QStringLiteral("-g"));
	(void)takeFlag(args, QStringLiteral("--overwrite"), QStringLiteral("-f"));
	const QString projectDir = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));
	if (!rejectUnknownFlags(args, QStringLiteral("preset"))) { return EXIT_FAILURE; }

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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("list-") + kind + QStringLiteral("s"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const bool includeAll = takeFlag(args, QStringLiteral("--all"));
	const bool includeLv2 = includeAll || takeFlag(args, QStringLiteral("--include-lv2"));
	const bool includeLadspa = includeAll || takeFlag(args, QStringLiteral("--include-ladspa"));
	const QString query = takeOptionValue(args, QStringLiteral("--query"), QStringLiteral("-q")).trimmed().toLower();
	if (!rejectUnknownFlags(args, QStringLiteral("list-") + kind + QStringLiteral("s"))) { return EXIT_FAILURE; }
	const bool needEngine = includeLv2 || includeLadspa;
	if (needEngine) { Engine::init(true); }
	else { ConfigManager::inst()->loadConfigFile(); }
	PluginFactory::setupSearchPaths();

	const Plugin::Type ptype = (kind == QStringLiteral("effect")) ? Plugin::Type::Effect : Plugin::Type::Instrument;
	const auto descriptors = getPluginFactory()->descriptors(ptype);

	std::vector<const Plugin::Descriptor*> sorted;
	for (const Plugin::Descriptor* desc : descriptors)
	{
		if (desc && desc->name) { sorted.push_back(desc); }
	}
	std::sort(sorted.begin(), sorted.end(), [](const Plugin::Descriptor* a, const Plugin::Descriptor* b)
	{
		return QString::fromUtf8(a->name) < QString::fromUtf8(b->name);
	});

	YAML::Node out(YAML::NodeType::Map);
	out["kind"] = toStd(kind);
	YAML::Node list(YAML::NodeType::Sequence);
	int lv2Available = 0;
	int ladspaAvailable = 0;
	bool lv2HostFound = false;
	bool ladspaHostFound = false;

	for (const Plugin::Descriptor* desc : sorted)
	{
		const QString dName = QString::fromUtf8(desc->name);
		const QString dispName = desc->displayName ? QString::fromUtf8(desc->displayName) : QString();
		const QString descText = desc->description ? QString::fromUtf8(desc->description) : QString();
		const bool matchesNative = query.isEmpty()
			|| dName.toLower().contains(query)
			|| dispName.toLower().contains(query)
			|| descText.toLower().contains(query);
		if (matchesNative)
		{
			YAML::Node item(YAML::NodeType::Map);
			item["name"] = desc->name;
			if (desc->displayName) { item["display_name"] = desc->displayName; }
			if (desc->description) { item["description"] = desc->description; }
			list.push_back(item);
		}

		if (desc->subPluginFeatures)
		{
			const QString low = dName.toLower();
			const bool isLv2 = (low == QStringLiteral("lv2effect") || low == QStringLiteral("lv2instrument"));
			const bool isLadspa = (low == QStringLiteral("ladspaeffect"));
			if (isLv2) { lv2HostFound = true; }
			if (isLadspa) { ladspaHostFound = true; }
			if (isLv2 || isLadspa)
			{
				Plugin::Descriptor::SubPluginFeatures::KeyList keys;
				desc->subPluginFeatures->listSubPluginKeys(desc, keys);
				if (isLv2) { lv2Available += static_cast<int>(keys.size()); }
				if (isLadspa) { ladspaAvailable += static_cast<int>(keys.size()); }

				if ((isLv2 && includeLv2) || (isLadspa && includeLadspa))
				{
					for (const auto& k : keys)
					{
						const QString sel = formatSubPluginSelector(dName, k);
						const QString subDisp = k.displayName();
						if (!query.isEmpty()
							&& !sel.toLower().contains(query)
							&& !subDisp.toLower().contains(query))
						{
							continue;
						}
						YAML::Node subItem(YAML::NodeType::Map);
						subItem["selector"] = toStd(sel);
						subItem["container"] = desc->name;
						subItem["format"] = isLv2 ? "lv2" : "ladspa";
						if (!subDisp.isEmpty()) { subItem["display_name"] = toStd(subDisp); }
						YAML::Node km(YAML::NodeType::Map);
						km.SetStyle(YAML::EmitterStyle::Flow);
						for (auto it = k.attributes.constBegin(); it != k.attributes.constEnd(); ++it)
						{
							km[toStd(it.key())] = toStd(it.value());
						}
						if (km.size() > 0) { subItem["plugin_key"] = km; }
						list.push_back(subItem);
					}
				}
			}
		}
	}
	out["count"] = static_cast<int>(list.size());
	if (lv2Available > 0 && !includeLv2) { out["lv2_available"] = lv2Available; }
	if (ladspaAvailable > 0 && !includeLadspa) { out["ladspa_available"] = ladspaAvailable; }
	if (includeLv2 && !lv2HostFound) { out["lv2_host_compiled"] = false; }
	if (includeLadspa && !ladspaHostFound && ptype == Plugin::Type::Effect) { out["ladspa_host_compiled"] = false; }
	out["plugins"] = list;
	if (needEngine) { Engine::destroy(); }
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdListSamples(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("list-samples"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	ConfigManager::inst()->loadConfigFile();

	AssetSearchQuery q;
	q.kind = QStringLiteral("sample");
	q.query = takeOptionValue(args, QStringLiteral("--query"), QStringLiteral("-q"));
	q.category = takeOptionValue(args, QStringLiteral("--category"), QStringLiteral("-c"));
	const QString limitStr = takeOptionValue(args, QStringLiteral("--limit"), QStringLiteral("-l"));
	q.limit = limitStr.isEmpty() ? 50 : limitStr.toInt();
	const QString proj = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));
	if (!rejectUnknownFlags(args, QStringLiteral("list-samples"))) { return EXIT_FAILURE; }

	const auto hits = AssetIndex::searchAssets(q, proj.isEmpty() ? QDir::currentPath() : proj);
	YAML::Node out(YAML::NodeType::Map);
	out["count"] = static_cast<int>(hits.size());
	YAML::Node items(YAML::NodeType::Sequence);
	for (const auto& e : hits) { items.push_back(assetEntryToYaml(e)); }
	out["samples"] = items;
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdListTargets(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("list-targets"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	if (!rejectUnknownFlags(args, QStringLiteral("list-targets"))) { return EXIT_FAILURE; }
	QString projectDir = QDir::currentPath();
	QString filter;
	if (args.size() >= 2)
	{
		projectDir = args[0];
		filter = args[1];
	}
	else if (args.size() == 1)
	{
		if (ProjectYamlFormat::isProjectPath(args[0]) || QFileInfo(args[0]).isDir())
		{
			projectDir = args[0];
		}
		else
		{
			filter = args[0];
		}
	}

	if (!ProjectYamlFormat::isProjectPath(projectDir))
	{
		QTextStream err(stderr);
		err << "Error: '" << projectDir << "' is not a Codepositor YAML project directory (missing project.yaml).\n";
		return EXIT_FAILURE;
	}

	const YamlCompileResult compiled = ProjectYamlFormat::compileProject(projectDir, false);
	if (!compiled.ok)
	{
		QTextStream err(stderr);
		for (const auto& d : compiled.diagnostics)
		{
			if (d.severity == YamlDiagnostic::Severity::Error)
			{
				err << d.file << ":" << d.line << ": " << d.message << "\n";
			}
		}
		return EXIT_FAILURE;
	}

	Engine::init(true);
	PluginFactory::setupSearchPaths();
	Song* song = Engine::getSong();

	QTemporaryDir tmpDir;
	DataFile df(compiled.compiledXml);
	const QString staged = tmpDir.filePath(QStringLiteral("targets.mmp"));
	df.writeFile(staged);
	song->loadProject(staged);

	const auto targets = ProjectYamlFormat::listAutomationTargets(song, compiled.trackSlugs, filter);
	Engine::destroy();

	YAML::Node out(YAML::NodeType::Map);
	out["project"] = toStd(compiled.projectRoot);
	if (!filter.isEmpty()) { out["filter"] = toStd(filter); }
	out["count"] = static_cast<int>(targets.size());
	YAML::Node seq(YAML::NodeType::Sequence);
	for (const auto& t : targets)
	{
		YAML::Node item(YAML::NodeType::Map);
		item.SetStyle(YAML::EmitterStyle::Flow);
		item["target"] = toStd(t.target);
		if (!t.label.isEmpty()) { item["label"] = toStd(t.label); }
		item["min"] = round2(t.minVal);
		item["max"] = round2(t.maxVal);
		item["value"] = round2(t.value);
		if (t.isLogarithmic) { item["scale"] = "log"; }
		seq.push_back(item);
	}
	out["targets"] = seq;
	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdDescribePlugin(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("describe-plugin"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const bool fullBlobs = takeFlag(args, QStringLiteral("--full"));
	const bool yamlSnippet = takeFlag(args, QStringLiteral("--yaml-snippet"));
	const bool minimalSnippet = takeFlag(args, QStringLiteral("--minimal"));
	const bool allSnippet = takeFlag(args, QStringLiteral("--all"));
	if (!rejectUnknownFlags(args, QStringLiteral("describe-plugin"))) { return EXIT_FAILURE; }

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor describe-plugin <plugin-name> [plugin2 ...] [--full] [--yaml-snippet] [--minimal|--all]\n";
		return EXIT_FAILURE;
	}

	Engine::init(true);
	PluginFactory::setupSearchPaths();

	auto describeSingle = [&](const QString& rawSelector, YAML::Node& resultOut, QString& errOut) -> bool
	{
		QString pluginName = rawSelector.trimmed();
		bool isSubPlugin = false;
		Plugin::Descriptor::SubPluginFeatures::Key subKey;
		Plugin::Type resolvedType = Plugin::Type::Effect;
		if (pluginName.startsWith(QStringLiteral("lv2:"), Qt::CaseInsensitive)
			|| pluginName.startsWith(QStringLiteral("ladspa:"), Qt::CaseInsensitive))
		{
			if (!resolveSubPluginSelector(pluginName, pluginName, subKey, resolvedType, errOut))
			{
				return false;
			}
			isSubPlugin = true;
		}
		else
		{
			pluginName = pluginName.toLower();
		}

		const auto info = getPluginFactory()->pluginInfo(pluginName.toUtf8().constData());
		if (info.isNull() || !info.descriptor)
		{
			errOut = QStringLiteral("plugin '%1' not found. Use 'list-instruments' or 'list-effects'.").arg(rawSelector);
			return false;
		}

		YAML::Node out(YAML::NodeType::Map);
		out["name"] = info.descriptor->name;
		if (isSubPlugin)
		{
			out["selector"] = toStd(formatSubPluginSelector(pluginName, subKey));
			const QString disp = subKey.displayName();
			if (!disp.isEmpty()) { out["display_name"] = toStd(disp); }
			YAML::Node km(YAML::NodeType::Map);
			km.SetStyle(YAML::EmitterStyle::Flow);
			for (auto it = subKey.attributes.constBegin(); it != subKey.attributes.constEnd(); ++it)
			{
				km[toStd(it.key())] = toStd(it.value());
			}
			if (km.size() > 0) { out["plugin_key"] = km; }
		}
		else
		{
			if (info.descriptor->displayName) { out["display_name"] = info.descriptor->displayName; }
			if (info.descriptor->description) { out["description"] = info.descriptor->description; }
		}
		out["type"] = (info.descriptor->type == Plugin::Type::Effect ? "effect" : "instrument");

		auto populateControlsAndDefaults = [&](SerializingObject* serialObj, QObject* modelRoot,
			QString& outControlsTag, std::map<QString, QString>& outDefaultMap)
		{
			QDomDocument doc(QStringLiteral("inspect"));
			QDomElement root = doc.createElement(QStringLiteral("root"));
			doc.appendChild(root);
			const QDomElement saved = serialObj->saveState(doc, root);
			outControlsTag = saved.tagName();

			const auto savedParams = extractSavedParams(saved);
			YAML::Node defaults(YAML::NodeType::Map);
			for (const auto& [k, rawVal] : savedParams)
			{
				outDefaultMap[k] = rawVal;
				defaults[toStd(k)] = cleanParamScalar(rawVal, fullBlobs);
			}
			if (defaults.size() > 0) { out["default_params"] = defaults; }

			const QList<AutomatableModel*> childModels = modelRoot->findChildren<AutomatableModel*>();
			const auto keyMap = probeModelParamKeys(serialObj, childModels);

			YAML::Node models(YAML::NodeType::Sequence);
			for (AutomatableModel* m : childModels)
			{
				if (!m) { continue; }
				const auto keyIt = keyMap.find(m);
				const QString paramKey = (keyIt != keyMap.end()) ? keyIt->second : QString();
				if (paramKey.isEmpty()) { continue; }

				YAML::Node mn(YAML::NodeType::Map);
				if (!paramKey.isEmpty()) { mn["param"] = toStd(paramKey); }
				if (!m->displayName().isEmpty()) { mn["label"] = toStd(m->displayName()); }
				mn["min"] = round4(m->minValue<float>());
				mn["max"] = round4(m->maxValue<float>());
				mn["step"] = round4(m->step<float>());
				mn["default"] = round4(m->initValue<float>());
				if (m->isScaleLogarithmic()) { mn["scale"] = "log"; }

				if (auto* cb = dynamic_cast<ComboBoxModel*>(m))
				{
					YAML::Node opts(YAML::NodeType::Sequence);
					opts.SetStyle(YAML::EmitterStyle::Flow);
					for (int idx = 0; idx < cb->size(); ++idx)
					{
						opts.push_back(toStd(QStringLiteral("%1=%2").arg(idx).arg(cb->itemText(idx))));
					}
					mn["enum"] = opts;
				}
				else if (!paramKey.isEmpty())
				{
					const QStringList knownEnum = knownEnumForParam(pluginName, paramKey);
					if (!knownEnum.isEmpty())
					{
						YAML::Node opts(YAML::NodeType::Sequence);
						opts.SetStyle(YAML::EmitterStyle::Flow);
						for (const QString& item : knownEnum) { opts.push_back(toStd(item)); }
						mn["enum"] = opts;
					}
				}
				models.push_back(mn);
			}
			if (models.size() > 0) { out["controls"] = models; }
		};

		QString controlsTag;
		std::map<QString, QString> defaultMap;

		if (info.descriptor->type == Plugin::Type::Instrument)
		{
			auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			if (track)
			{
				Instrument* inst = isSubPlugin
					? track->loadInstrument(pluginName, &subKey)
					: track->loadInstrument(pluginName);
				if (inst)
				{
					populateControlsAndDefaults(inst, inst, controlsTag, defaultMap);
				}
			}
		}
		else if (info.descriptor->type == Plugin::Type::Effect)
		{
			EffectChain fxChain(nullptr);
			Effect* eff = Effect::instantiate(pluginName, &fxChain, isSubPlugin ? &subKey : nullptr);
			if (eff && eff->isOkay() && eff->controls())
			{
				EffectControls* ctrls = eff->controls();
				out["controls_tag"] = toStd(ctrls->nodeName());
				populateControlsAndDefaults(ctrls, ctrls, controlsTag, defaultMap);
			}
			delete eff;
		}

		if (yamlSnippet)
		{
			// Collect non-blob parameters, filtering sync bookkeeping keys unless --all is passed
			std::vector<std::pair<QString, QString>> entries;
			for (const auto& [k, v] : defaultMap)
			{
				if (!fullBlobs && v.size() > 128) { continue; }
				if (!allSnippet && isSecondarySyncParam(k)) { continue; }
				entries.emplace_back(k, v);
			}
			if (minimalSnippet && entries.size() > 16)
			{
				std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b)
				{
					return snippetParamPriority(a.first) < snippetParamPriority(b.first);
				});
				entries.resize(16);
				std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b)
				{
					return a.first < b.first;
				});
			}

			YAML::Node snippet(YAML::NodeType::Map);
			if (info.descriptor->type == Plugin::Type::Instrument)
			{
				snippet["name"] = isSubPlugin && out["display_name"]
					? out["display_name"]
					: YAML::Node(info.descriptor->displayName ? info.descriptor->displayName : info.descriptor->name);
				snippet["type"] = "instrument";
				snippet["instrument"] = info.descriptor->name;
				if (isSubPlugin && out["plugin_key"]) { snippet["plugin_key"] = out["plugin_key"]; }
				snippet["vol"] = 75;
				snippet["mixer_channel"] = 0;
				YAML::Node params(YAML::NodeType::Map);
				for (const auto& [k, v] : entries) { params[toStd(k)] = cleanParamScalar(v, fullBlobs); }
				if (params.size() > 0) { snippet["params"] = params; }
			}
			else
			{
				YAML::Node effEntry(YAML::NodeType::Map);
				effEntry["name"] = info.descriptor->name;
				effEntry["on"] = true;
				effEntry["wet"] = 1.0;
				if (isSubPlugin && out["plugin_key"]) { effEntry["plugin_key"] = out["plugin_key"]; }
				if (!controlsTag.isEmpty())
				{
					YAML::Node ctrl(YAML::NodeType::Map);
					ctrl["tag"] = toStd(controlsTag);
					YAML::Node attrs(YAML::NodeType::Map);
					for (const auto& [k, v] : entries) { attrs[toStd(k)] = cleanParamScalar(v, fullBlobs); }
					if (attrs.size() > 0) { ctrl["attrs"] = attrs; }
					YAML::Node ctrlSeq(YAML::NodeType::Sequence);
					ctrlSeq.push_back(ctrl);
					effEntry["controls"] = ctrlSeq;
				}
				YAML::Node effSeq(YAML::NodeType::Sequence);
				effSeq.push_back(effEntry);
				YAML::Node fxChainNode(YAML::NodeType::Map);
				fxChainNode["enabled"] = true;
				fxChainNode["effects"] = effSeq;
				snippet["fx_chain"] = fxChainNode;
			}
			resultOut = snippet;
			return true;
		}

		resultOut = out;
		return true;
	};

	if (args.size() == 1)
	{
		YAML::Node single;
		QString errMsg;
		const bool ok = describeSingle(args.first().trimmed(), single, errMsg);
		Engine::destroy();
		if (!ok)
		{
			QTextStream err(stderr);
			err << "Error: " << errMsg << "\n";
			return EXIT_FAILURE;
		}
		writeOut(single, fmt);
		return EXIT_SUCCESS;
	}

	YAML::Node multi(YAML::NodeType::Map);
	YAML::Node seq(YAML::NodeType::Sequence);
	for (const QString& rawName : args)
	{
		YAML::Node item;
		QString errMsg;
		if (!describeSingle(rawName.trimmed(), item, errMsg))
		{
			Engine::destroy();
			QTextStream err(stderr);
			err << "Error: " << errMsg << "\n";
			return EXIT_FAILURE;
		}
		seq.push_back(item);
	}
	Engine::destroy();
	multi[yamlSnippet ? "snippets" : "plugins"] = seq;
	writeOut(multi, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdSynth(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("synth"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);

	ProceduralSynthOptions opts;
	const QString outPath = takeOptionValue(args, QStringLiteral("--output"), QStringLiteral("-o"));
	opts.rightExpression = takeOptionValue(args, QStringLiteral("--expr-r"));
	const QString durStr = takeOptionValue(args, QStringLiteral("--duration"), QStringLiteral("-d"));
	const QString srStr = takeOptionValue(args, QStringLiteral("--samplerate"), QStringLiteral("-s"));
	const QString freqStr = takeOptionValue(args, QStringLiteral("--freq"), QStringLiteral("-f"));
	const QString lpStr = takeOptionValue(args, QStringLiteral("--lowpass"));
	const QString hpStr = takeOptionValue(args, QStringLiteral("--highpass"));
	const QString fiStr = takeOptionValue(args, QStringLiteral("--fade-in"));
	const QString foStr = takeOptionValue(args, QStringLiteral("--fade-out"));
	const QString flStr = takeOptionValue(args, QStringLiteral("--fade-loop"));
	opts.bytebeatMode = takeFlag(args, QStringLiteral("--bytebeat"));
	if (takeFlag(args, QStringLiteral("--no-normalize"))) { opts.normalize = false; }
	if (!rejectUnknownFlags(args, QStringLiteral("synth"))) { return EXIT_FAILURE; }

	if (!durStr.isEmpty()) { opts.durationSec = durStr.toDouble(); }
	if (!srStr.isEmpty()) { opts.sampleRate = srStr.toInt(); }
	if (!freqStr.isEmpty()) { opts.baseFreqHz = freqStr.toDouble(); }
	if (!lpStr.isEmpty()) { opts.lowpassHz = lpStr.toDouble(); }
	if (!hpStr.isEmpty()) { opts.highpassHz = hpStr.toDouble(); }
	if (!fiStr.isEmpty()) { opts.fadeInSec = fiStr.toDouble(); }
	if (!foStr.isEmpty()) { opts.fadeOutSec = foStr.toDouble(); }
	if (!flStr.isEmpty()) { opts.fadeLoopSec = flStr.toDouble(); }

	if (args.isEmpty() || outPath.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor synth \"<expr>\" -o <out.wav> [--expr-r \"<expr>\"] "
			<< "[--duration 1.0] [--samplerate 44100] [--freq 220] [--lowpass Hz] [--highpass Hz] "
			<< "[--fade-in s] [--fade-out s] [--fade-loop s] [--bytebeat] [--no-normalize]\n";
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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("index"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	ConfigManager::inst()->loadConfigFile();

	const bool rebuild = takeFlag(args, QStringLiteral("--rebuild"));
	const QString projectDir = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));
	const QString factoryOut = takeOptionValue(args, QStringLiteral("--factory-out"));
	if (!rejectUnknownFlags(args, QStringLiteral("index"))) { return EXIT_FAILURE; }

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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("search-assets"));
		return EXIT_SUCCESS;
	}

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
	if (takeFlag(args, QStringLiteral("--include-unavailable"))) { q.includeUnavailable = true; }
	const QString limitStr = takeOptionValue(args, QStringLiteral("--limit"), QStringLiteral("-l"));
	if (!limitStr.isEmpty()) { q.limit = limitStr.toInt(); }
	const QString proj = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));
	if (!rejectUnknownFlags(args, QStringLiteral("search-assets"))) { return EXIT_FAILURE; }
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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("render"));
		return EXIT_SUCCESS;
	}

	const OutputFormat outFmt = extractFormat(args);

	const QString outputPath = takeOptionValue(args, QStringLiteral("--output"), QStringLiteral("-o"));
	const QString audioFmtStr = takeOptionValue(args, QStringLiteral("--audio-format"), QStringLiteral("-f"));
	const QString barsSpec = takeOptionValue(args, QStringLiteral("--bars"));
	const QString prerollSpec = takeOptionValue(args, QStringLiteral("--preroll"));
	const QString tracksFilter = takeOptionValue(args, QStringLiteral("--tracks"));
	const QString srStr = takeOptionValue(args, QStringLiteral("--samplerate"), QStringLiteral("-s"));
	const QString brStr = takeOptionValue(args, QStringLiteral("--bitrate"), QStringLiteral("-b"));
	const bool stemsMode = takeFlag(args, QStringLiteral("--stems"));
	const bool uniformFlag = takeFlag(args, QStringLiteral("--uniform-length"));
	const bool noUniformFlag = takeFlag(args, QStringLiteral("--no-uniform-length"));
	const bool bypassMasterFx = takeFlag(args, QStringLiteral("--bypass-master-fx"));
	const QString jobsStr = takeOptionValue(args, QStringLiteral("--jobs"), QStringLiteral("-j"));
	const bool floatDepth = takeFlag(args, QStringLiteral("--float"), QStringLiteral("-a"));
	if (!rejectUnknownFlags(args, QStringLiteral("render"))) { return EXIT_FAILURE; }

	const QString inputPath = args.isEmpty() ? QDir::currentPath() : args.first();
	if (outputPath.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor render [project-dir] -o <out.wav|mp3|flac|ogg|stems-dir> "
			<< "[--bars START-END] [--preroll 1b] [--tracks slug1,slug2] [--stems] [-s 44100] [-b 192] [--float]\n";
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

	RenderSyncOptions ro;
	ro.inputPath = inputPath;
	ro.outputPath = outputPath;
	ro.format = exportFmt;
	ro.settings = os;
	ro.stemsMode = stemsMode;
	ro.uniformLength = noUniformFlag ? false : (uniformFlag || stemsMode);
	ro.bypassMasterFx = bypassMasterFx;
	ro.bypassMasterFxForStems = bypassMasterFx;
	ro.jobs = jobsStr.isEmpty() ? 0 : std::max(1, jobsStr.toInt());
	ro.barsSpec = barsSpec;
	ro.prerollSpec = prerollSpec;
	ro.tracksFilter = tracksFilter;

	const RenderSyncResult res = renderProjectParallelIfEligible(ro);
	if (!res.ok)
	{
		QTextStream err(stderr);
		err << "Error: " << res.error << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["status"] = "ok";
	out["input"] = toStd(inputPath);
	out["output"] = toStd(outputPath);
	if (stemsMode) { out["mode"] = "stems"; }
	else { out["mode"] = "mix"; }
	if (bypassMasterFx) { out["bypass_master_fx"] = true; }
	if (!barsSpec.isEmpty()) { out["bars"] = toStd(barsSpec); }
	if (!prerollSpec.isEmpty()) { out["preroll"] = toStd(prerollSpec); }
	if (!tracksFilter.isEmpty()) { out["tracks"] = toStd(tracksFilter); }
	out["sample_rate"] = sampleRate;
	if (stemsMode && !res.renderedStems.empty())
	{
		YAML::Node stemList(YAML::NodeType::Sequence);
		for (const auto& [slug, path] : res.renderedStems)
		{
			YAML::Node s(YAML::NodeType::Map);
			s.SetStyle(YAML::EmitterStyle::Flow);
			s["slug"] = toStd(slug);
			s["file"] = toStd(path);
			stemList.push_back(s);
		}
		out["stems"] = stemList;
	}
	if (!res.warnings.isEmpty())
	{
		YAML::Node w(YAML::NodeType::Sequence);
		for (const QString& msg : res.warnings) { w.push_back(toStd(msg)); }
		out["warnings"] = w;
	}
	writeOut(out, outFmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdMixReport(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("mix-report"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const QString barsSpec = takeOptionValue(args, QStringLiteral("--bars"));
	const QString prerollSpec = takeOptionValue(args, QStringLiteral("--preroll"));
	const QString jobsStr = takeOptionValue(args, QStringLiteral("--jobs"), QStringLiteral("-j"));
	const bool postMasterStems = takeFlag(args, QStringLiteral("--post-master-stems"));
	const QString checkProfile = takeOptionValue(args, QStringLiteral("--check-profile"));
	if (!rejectUnknownFlags(args, QStringLiteral("mix-report"))) { return EXIT_FAILURE; }
	const QString projectDir = args.isEmpty() ? QDir::currentPath() : args.first();

	if (!checkProfile.isEmpty())
	{
		YAML::Node dummy;
		QString profErr;
		AudioAnalysisReport dummyRep;
		if (!evaluateMixProfile(dummyRep, checkProfile, dummy, profErr))
		{
			QTextStream err(stderr);
			err << "Error: " << profErr << "\n";
			return EXIT_FAILURE;
		}
	}

	QTemporaryDir tmpDir;
	if (!tmpDir.isValid())
	{
		QTextStream err(stderr);
		err << "Error: failed to create temporary directory for mix-report\n";
		return EXIT_FAILURE;
	}

	const OutputSettings os(44100, 192, OutputSettings::BitDepth::Depth16Bit, OutputSettings::StereoMode::JointStereo);

	// Render master mix + per-track stems in a single Engine session
	const QString masterWav = tmpDir.filePath(QStringLiteral("master.wav"));
	const QString stemsDir = tmpDir.filePath(QStringLiteral("stems"));
	RenderSyncOptions masterOpts;
	masterOpts.inputPath = projectDir;
	masterOpts.outputPath = masterWav;
	masterOpts.stemsOutputDir = stemsDir;
	masterOpts.format = ProjectRenderer::ExportFileFormat::Wave;
	masterOpts.settings = os;
	masterOpts.stemsMode = false;
	masterOpts.uniformLength = true;
	masterOpts.bypassMasterFx = false;
	masterOpts.bypassMasterFxForStems = !postMasterStems;
	masterOpts.jobs = jobsStr.isEmpty() ? 0 : std::max(1, jobsStr.toInt());
	masterOpts.barsSpec = barsSpec;
	masterOpts.prerollSpec = prerollSpec;

	const RenderSyncResult masterRes = renderProjectParallelIfEligible(masterOpts);
	if (!masterRes.ok)
	{
		QTextStream err(stderr);
		err << "Error: " << masterRes.error << "\n";
		return EXIT_FAILURE;
	}

	const AudioAnalysisReport masterRep = AudioAnalyzer::analyzeFile(masterWav);
	if (!masterRep.ok)
	{
		QTextStream err(stderr);
		err << "Error: " << masterRep.error << "\n";
		return EXIT_FAILURE;
	}

	YAML::Node out(YAML::NodeType::Map);
	out["project"] = toStd(projectDir);
	out["stems_fx_mode"] = postMasterStems ? "post-master" : "pre-master";
	if (!barsSpec.isEmpty()) { out["bars"] = toStd(barsSpec); }
	if (!prerollSpec.isEmpty()) { out["preroll"] = toStd(prerollSpec); }
	out["master"] = analysisToYaml(masterRep);

	// Order stems by slug ascending for predictable reading
	auto stems = masterRes.renderedStems;
	std::sort(stems.begin(), stems.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

	QStringList reportWarnings = masterRes.warnings;
	if (masterRep.clippingSamples > 0)
	{
		reportWarnings.append(QStringLiteral("Master clips (%1 samples); reduce bus/master gain or add limiting")
			.arg(masterRep.clippingSamples));
	}
	if (!masterRep.isSilent && masterRep.lrCorrelation < 0.5f)
	{
		reportWarnings.append(QStringLiteral("Master L/R correlation is %1 (< 0.50); check stereo wideners / phase cancellation")
			.arg(masterRep.lrCorrelation, 0, 'f', 2));
	}

	const std::set<QString> priorSustainedTracks = findTracksWithPriorSustainedNotes(projectDir, barsSpec, prerollSpec);
	static const QRegularExpression lowEndSlugRe(QStringLiteral("(kick|bass|sub|808)"), QRegularExpression::CaseInsensitiveOption);

	YAML::Node trackSeq(YAML::NodeType::Sequence);
	for (const auto& [slug, wavPath] : stems)
	{
		const AudioAnalysisReport rep = AudioAnalyzer::analyzeFile(wavPath);
		YAML::Node tn(YAML::NodeType::Map);
		tn.SetStyle(YAML::EmitterStyle::Flow);
		tn["slug"] = toStd(slug);
		tn["silent"] = rep.ok ? rep.isSilent : true;
		if (rep.ok)
		{
			tn["peak_db"] = round2(rep.peakDb);
			tn["lufs_approx_db"] = round2(rep.lufsApproxDb);
			tn["clipping_samples"] = rep.clippingSamples;
			tn["centroid_hz"] = round2(rep.spectralCentroidHz);
			tn["stereo_width"] = round2(rep.stereoWidth);
			tn["lr_correlation"] = round2(rep.lrCorrelation);

			if (rep.isSilent)
			{
				if (priorSustainedTracks.count(slug) > 0)
				{
					reportWarnings.append(QStringLiteral("Track '%1' is silent in --bars %2 but has sustained note(s) triggered before preroll; split long loops into 2b-4b blocks or increase --preroll")
						.arg(slug, barsSpec));
				}
			}
			else
			{
				if (rep.clippingSamples > 0)
				{
					reportWarnings.append(QStringLiteral("Track '%1' clips (%2 samples, peak %3 dB); lower track vol or bus gain")
						.arg(slug).arg(rep.clippingSamples).arg(rep.peakDb, 0, 'f', 2));
				}
				else if (rep.peakDb > -1.0f)
				{
					reportWarnings.append(QStringLiteral("Track '%1' is hot (peak %2 dB); consider reducing vol by ~%3 dB")
						.arg(slug).arg(rep.peakDb, 0, 'f', 2).arg(rep.peakDb + 3.0f, 0, 'f', 1));
				}
				if (rep.lrCorrelation < 0.0f)
				{
					reportWarnings.append(QStringLiteral("Track '%1' has negative L/R correlation (%2); reduce stereoenhancer width or opposing L/R detune")
						.arg(slug).arg(rep.lrCorrelation, 0, 'f', 2));
				}
				if (lowEndSlugRe.match(slug).hasMatch() && rep.stereoWidth > 0.05f)
				{
					reportWarnings.append(QStringLiteral("Low-end track '%1' has stereo_width %2 (> 0.05); keep kick/bass/sub mono")
						.arg(slug).arg(rep.stereoWidth, 0, 'f', 2));
				}
				if (!masterRep.isSilent && rep.lufsApproxDb < masterRep.lufsApproxDb - 22.0f)
				{
					reportWarnings.append(QStringLiteral("Track '%1' is very quiet (%2 LUFS vs master %3 LUFS); consider raising vol")
						.arg(slug).arg(rep.lufsApproxDb, 0, 'f', 1).arg(masterRep.lufsApproxDb, 0, 'f', 1));
				}
			}
		}
		trackSeq.push_back(tn);
	}
	out["tracks"] = trackSeq;

	if (!checkProfile.isEmpty())
	{
		YAML::Node profNode;
		QString profErr;
		if (evaluateMixProfile(masterRep, checkProfile, profNode, profErr))
		{
			out["profile_check"] = profNode;
		}
	}

	if (!reportWarnings.isEmpty())
	{
		YAML::Node w(YAML::NodeType::Sequence);
		for (const QString& msg : reportWarnings) { w.push_back(toStd(msg)); }
		out["warnings"] = w;
	}

	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdAnalyze(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("analyze"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const QString fromStr = takeOptionValue(args, QStringLiteral("--from"));
	const QString toStr = takeOptionValue(args, QStringLiteral("--to"));
	const QString bpmStr = takeOptionValue(args, QStringLiteral("--bpm"));
	const QString sectionsStr = takeOptionValue(args, QStringLiteral("--sections"));
	const QString barsGridStr = takeOptionValue(args, QStringLiteral("--bars-grid"));
	const QString checkProfile = takeOptionValue(args, QStringLiteral("--check-profile"));
	if (!rejectUnknownFlags(args, QStringLiteral("analyze"))) { return EXIT_FAILURE; }

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor analyze <audio-file|project-dir> [--from T] [--to T] [--bpm N] [--sections R1,R2] [--bars-grid 4b]\n";
		return EXIT_FAILURE;
	}

	const double bpm = bpmStr.isEmpty() ? detectProjectBpmFromPath(args.first(), 0.0) : bpmStr.toDouble();

	QTemporaryDir tmpDir;
	QString audioFile = args.first();
	if (ProjectYamlFormat::isProjectPath(audioFile))
	{
		const QString tmpWav = tmpDir.filePath(QStringLiteral("analyze_render.wav"));
		RenderSyncOptions ro;
		ro.inputPath = audioFile;
		ro.outputPath = tmpWav;
		ro.format = ProjectRenderer::ExportFileFormat::Wave;
		ro.settings = OutputSettings(44100, 160, OutputSettings::BitDepth::Depth16Bit, OutputSettings::StereoMode::JointStereo);
		const RenderSyncResult rr = renderProjectSync(ro);
		if (!rr.ok)
		{
			QTextStream err(stderr);
			err << "Error: " << rr.error << "\n";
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

	auto buildSectionNode = [&](const QString& label, double sSec, double eSec) -> YAML::Node
	{
		const AudioAnalysisReport srep = AudioAnalyzer::analyzeFile(audioFile, sSec, eSec);
		YAML::Node sn(YAML::NodeType::Map);
		sn.SetStyle(YAML::EmitterStyle::Flow);
		sn["range"] = toStd(label);
		if (srep.ok)
		{
			sn["silent"] = srep.isSilent;
			sn["peak_db"] = round2(srep.peakDb);
			sn["lufs_approx_db"] = round2(srep.lufsApproxDb);
			sn["clipping_samples"] = srep.clippingSamples;
			sn["centroid_hz"] = round2(srep.spectralCentroidHz);
			sn["stereo_width"] = round2(srep.stereoWidth);
			sn["lr_correlation"] = round2(srep.lrCorrelation);
		}
		return sn;
	};

	if (!sectionsStr.isEmpty())
	{
		YAML::Node secSeq(YAML::NodeType::Sequence);
		for (const QString& token : sectionsStr.split(QLatin1Char(','), Qt::SkipEmptyParts))
		{
			const QString trimmed = token.trimmed();
			const int dash = trimmed.indexOf(QLatin1Char('-'));
			if (dash <= 0 || dash >= trimmed.size() - 1)
			{
				QTextStream err(stderr);
				err << "Error: invalid section range '" << trimmed << "' (expected START-END, e.g. 0-9.4)\n";
				return EXIT_FAILURE;
			}
			const double sSec = MusicalNotation::parseTimeSeconds(trimmed.left(dash), bpm).value_or(0.0);
			const double eSec = MusicalNotation::parseTimeSeconds(trimmed.mid(dash + 1), bpm).value_or(rep.durationSec);
			secSeq.push_back(buildSectionNode(trimmed, sSec, eSec));
		}
		out["sections"] = secSeq;
	}
	else if (!barsGridStr.isEmpty())
	{
		const double effBpm = bpm > 10.0 ? bpm : 120.0;
		const int stepBars = std::max(1, parsePrerollBars(barsGridStr));
		const double secPerBar = 4.0 * (60.0 / effBpm);
		const double windowSec = static_cast<double>(stepBars) * secPerBar;
		YAML::Node secSeq(YAML::NodeType::Sequence);
		int barCursor = 1;
		for (double t = 0.0; t + 0.05 < rep.durationSec; t += windowSec, barCursor += stepBars)
		{
			const double tEnd = std::min(static_cast<double>(rep.durationSec), t + windowSec);
			const double actualDur = tEnd - t;
			QString label;
			if (actualDur < windowSec * 0.90)
			{
				const int partialBars = std::max(1, static_cast<int>(std::ceil(actualDur / secPerBar)));
				if (partialBars <= 1)
				{
					label = QStringLiteral("bars %1 (tail, %2s)").arg(barCursor).arg(actualDur, 0, 'f', 1);
				}
				else
				{
					label = QStringLiteral("bars %1-%2 (partial, %3s)")
						.arg(barCursor).arg(barCursor + partialBars - 1).arg(actualDur, 0, 'f', 1);
				}
			}
			else
			{
				label = QStringLiteral("bars %1-%2").arg(barCursor).arg(barCursor + stepBars - 1);
			}
			secSeq.push_back(buildSectionNode(label, t, tEnd));
		}
		out["bars_grid_bpm"] = round2(effBpm);
		out["sections"] = secSeq;
	}

	if (!checkProfile.isEmpty())
	{
		YAML::Node profNode;
		QString profErr;
		if (!evaluateMixProfile(rep, checkProfile, profNode, profErr))
		{
			QTextStream err(stderr);
			err << "Error: " << profErr << "\n";
			return EXIT_FAILURE;
		}
		out["profile_check"] = profNode;
	}

	writeOut(out, fmt);
	return EXIT_SUCCESS;
}

int CodepositorCli::cmdAnalyzeRef(const QStringList& rawArgs)
{
	QStringList args = rawArgs;
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("analyze-ref"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const QString roleStr = takeOptionValue(args, QStringLiteral("--role"), QStringLiteral("-r")).toLower();
	const QString fromStr = takeOptionValue(args, QStringLiteral("--from"));
	const QString toStr = takeOptionValue(args, QStringLiteral("--to"));
	const QString bpmStr = takeOptionValue(args, QStringLiteral("--bpm"));
	const QString maxEventsStr = takeOptionValue(args, QStringLiteral("--max-events"));
	const bool summaryOnly = takeFlag(args, QStringLiteral("--summary"));
	const bool fullEvents = takeFlag(args, QStringLiteral("--full"));
	if (!rejectUnknownFlags(args, QStringLiteral("analyze-ref"))) { return EXIT_FAILURE; }
	const double bpm = bpmStr.isEmpty() ? 0.0 : bpmStr.toDouble();
	const std::size_t maxEvents = fullEvents
		? static_cast<std::size_t>(1000000)
		: static_cast<std::size_t>(maxEventsStr.isEmpty() ? 64 : std::max(0, maxEventsStr.toInt()));

	if (args.isEmpty())
	{
		QTextStream err(stderr);
		err << "Usage: codepositor analyze-ref <audio-file> [--role auto|melody|bass|drums|chords] "
			<< "[--from T] [--to T] [--bpm N] [--summary] [--max-events 64] [--full]\n";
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
	if (ref.estimatedBpm > 0.0f) { out["estimated_bpm"] = round2(ref.estimatedBpm); }
	else { out["estimated_bpm"] = YAML::Node(YAML::NodeType::Null); }
	if (!ref.detectedKey.isEmpty()) { out["detected_key"] = toStd(ref.detectedKey); }
	else { out["detected_key"] = YAML::Node(YAML::NodeType::Null); }
	out["acoustics"] = analysisToYaml(ref.acoustics);

	if (!ref.notes.empty())
	{
		out["total_notes"] = static_cast<int>(ref.notes.size());
		if (!summaryOnly)
		{
			YAML::Node seq(YAML::NodeType::Sequence);
			const std::size_t limit = std::min(ref.notes.size(), maxEvents);
			for (std::size_t i = 0; i < limit; ++i)
			{
				const auto& ev = ref.notes[i];
				YAML::Node n(YAML::NodeType::Map);
				n.SetStyle(YAML::EmitterStyle::Flow);
				n["start_sec"] = round2(ev.startSec);
				n["dur_sec"] = round2(ev.durationSec);
				n["note"] = toStd(MusicalNotation::formatNote(ev.midiKey));
				n["vel"] = ev.velocity;
				seq.push_back(n);
			}
			out["extracted_notes"] = seq;
			if (ref.notes.size() > limit)
			{
				out["notes_truncated"] = true;
			}
		}
	}

	if (!ref.drumHits.empty())
	{
		std::map<QString, int> bandCounts;
		for (const auto& hit : ref.drumHits) { ++bandCounts[hit.band]; }
		YAML::Node dsum(YAML::NodeType::Map);
		dsum.SetStyle(YAML::EmitterStyle::Flow);
		dsum["total"] = static_cast<int>(ref.drumHits.size());
		for (const auto& [band, cnt] : bandCounts) { dsum[toStd(band)] = cnt; }
		out["drum_summary"] = dsum;

		if (!summaryOnly)
		{
			YAML::Node seq(YAML::NodeType::Sequence);
			const std::size_t limit = std::min(ref.drumHits.size(), maxEvents);
			for (std::size_t i = 0; i < limit; ++i)
			{
				const auto& hit = ref.drumHits[i];
				YAML::Node n(YAML::NodeType::Map);
				n.SetStyle(YAML::EmitterStyle::Flow);
				n["t_sec"] = round2(hit.timeSec);
				n["band"] = toStd(hit.band);
				n["vel"] = hit.velocity;
				seq.push_back(n);
			}
			out["drum_hits"] = seq;
			if (ref.drumHits.size() > limit)
			{
				out["drum_hits_truncated"] = true;
			}
		}
	}

	if (!ref.chords.empty())
	{
		YAML::Node seq(YAML::NodeType::Sequence);
		const std::size_t limit = summaryOnly ? std::min<std::size_t>(ref.chords.size(), 32) : std::min(ref.chords.size(), maxEvents);
		for (std::size_t i = 0; i < limit; ++i)
		{
			const auto& ch = ref.chords[i];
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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("match-assets"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	ConfigManager::inst()->loadConfigFile();

	const QString kind = takeOptionValue(args, QStringLiteral("--kind"), QStringLiteral("-k"));
	const QString category = takeOptionValue(args, QStringLiteral("--category"), QStringLiteral("-c"));
	QString topStr = takeOptionValue(args, QStringLiteral("--top"), QStringLiteral("-n"));
	const QString limitStr = takeOptionValue(args, QStringLiteral("--limit"), QStringLiteral("-l"));
	if (topStr.isEmpty()) { topStr = limitStr; }
	const QString fromStr = takeOptionValue(args, QStringLiteral("--from"));
	const QString toStr = takeOptionValue(args, QStringLiteral("--to"));
	const QString bpmStr = takeOptionValue(args, QStringLiteral("--bpm"));
	const QString proj = takeOptionValue(args, QStringLiteral("--project"), QStringLiteral("-p"));
	if (!rejectUnknownFlags(args, QStringLiteral("match-assets"))) { return EXIT_FAILURE; }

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
	if (wantHelp(args))
	{
		printCommandHelp(QStringLiteral("compare"));
		return EXIT_SUCCESS;
	}

	const OutputFormat fmt = extractFormat(args);
	const QString fromStr = takeOptionValue(args, QStringLiteral("--from"));
	const QString toStr = takeOptionValue(args, QStringLiteral("--to"));
	const QString refFromStr = takeOptionValue(args, QStringLiteral("--ref-from"));
	const QString refToStr = takeOptionValue(args, QStringLiteral("--ref-to"));
	const QString bpmStr = takeOptionValue(args, QStringLiteral("--bpm"));
	if (!rejectUnknownFlags(args, QStringLiteral("compare"))) { return EXIT_FAILURE; }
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
