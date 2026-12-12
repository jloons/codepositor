/*
 * ProjectYamlFormat.h - 2-stage granular YAML project compiler, writer & preset manager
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

#ifndef LMMS_PROJECT_YAML_FORMAT_H
#define LMMS_PROJECT_YAML_FORMAT_H

#include <map>
#include <memory>
#include <vector>

#include <QByteArray>
#include <QDomDocument>
#include <QString>
#include <QStringList>

#include "CodepositorCli.h"
#include "DataFile.h"
#include "MusicalNotation.h"
#include "lmms_export.h"

namespace YAML
{
class Node;
}

namespace lmms
{

class AutomatableModel;
class Song;

struct YamlDiagnostic
{
	enum class Severity
	{
		Error,
		Warning
	};

	Severity severity = Severity::Error;
	QString file;
	int line = 0;
	int column = 0;
	QString message;
};

struct YamlCompileResult
{
	bool ok = false;
	std::vector<YamlDiagnostic> diagnostics;
	QByteArray compiledXml;
	QString projectRoot;
	QString projectName;
	float bpm = 120.0f;
	int timeSigNum = 4;
	int timeSigDen = 4;
	QString keySignature;
	QStringList trackSlugs; // exact track directory slugs in compiled order

	bool hasErrors() const;
};

struct TrackSummary
{
	QString slug;
	QString name;
	QString type;
	QString instrument;
	int mixerChannel = 0;
	bool muted = false;
	bool solo = false;
	QStringList clipFiles;
	int noteCount = 0;
};

struct MixerChannelSummary
{
	int index = 0;
	QString slug;
	QString name;
	float volume = 1.0f;
	bool muted = false;
	QStringList effects;
};

struct AutomationTargetInfo
{
	QString target;
	QString label;
	float minVal = 0.0f;
	float maxVal = 1.0f;
	float value = 0.0f;
	bool isLogarithmic = false;
	AutomatableModel* model = nullptr;
};

struct ProjectSummary
{
	bool ok = false;
	QString projectRoot;
	QString name;
	float bpm = 120.0f;
	int timeSigNum = 4;
	int timeSigDen = 4;
	QString keySignature;
	float masterVolume = 100.0f;
	int masterPitch = 0;
	int lengthBars = 0;
	std::vector<TrackSummary> tracks;
	std::vector<MixerChannelSummary> mixerChannels;
	QStringList localSamples;
	QStringList localPresets;
	std::vector<YamlDiagnostic> diagnostics;
};

class LMMS_EXPORT ProjectYamlFormat
{
public:
	static constexpr const char* RootManifestName = "project.yaml";
	static constexpr const char* UiStateFileName = ".codepositor-ui.yaml";

	//! Return true if path is a Codepositor project directory or its project.yaml file
	static bool isProjectPath(const QString& path);

	//! Resolve a directory or project.yaml file path to its canonical project root directory
	static QString resolveProjectRoot(const QString& path);

	//! Stage 1: Granular unit-compile and validate a single YAML file within a project
	static YamlCompileResult compileFile(const QString& projectRoot, const QString& filePath);

	//! Stage 1 + 2: Compile and link an entire Codepositor YAML project directory into LMMS XML
	static YamlCompileResult compileProject(const QString& projectPath, bool includeUiState = true);

	//! Load a compiled YAML project directly into a DataFile
	static std::unique_ptr<DataFile> loadAsDataFile(const QString& projectPath,
		std::vector<YamlDiagnostic>* outDiagnostics = nullptr,
		bool includeUiState = true);

	//! Decompose an LMMS DataFile (SongProject) into an in-memory map of relative path -> file bytes (no disk writes)
	static bool serializeDataFileToVirtualFiles(const DataFile& dataFile, const QString& projectDir,
		std::map<QString, QByteArray>& outFiles, QString* errorOut = nullptr);

	//! Decompose an LMMS DataFile (SongProject) into a Codepositor YAML project directory
	static bool writeProjectFromDataFile(const DataFile& dataFile, const QString& projectDir,
		QString* errorOut = nullptr, bool writeUiState = true);

	//! Incrementally write only files whose serialized content differs from baselineFiles,
	//! removing files that existed in baselineFiles and are no longer present, then updating baselineFiles.
	static bool writeProjectIncremental(const DataFile& dataFile, const QString& projectDir,
		std::map<QString, QByteArray>& baselineFiles, QStringList* outWrittenFiles = nullptr,
		QStringList* outRemovedFiles = nullptr, QString* errorOut = nullptr, bool writeUiState = true);

	//! Import a modern LMMS (.mmp / .mmpz) file into a Codepositor YAML project directory
	static bool importModernLmmsProject(const QString& lmmsFilePath, const QString& targetDir,
		QString* errorOut = nullptr);

	//! Write a single MIDI clip YAML file from imported MIDI notes
	static bool writeMidiClipYaml(const QString& clipFilePath, const QString& clipName,
		const std::vector<ImportedMidiNote>& notes, const TimeSig& sig = TimeSig(4, 4),
		QString* errorOut = nullptr);

	//! Scaffold a brand-new Codepositor project directory (project.yaml, starter track, .gitignore, SKILL.md)
	static bool scaffoldProject(const QString& projectDir, const QString& projectName = QString(),
		const QString& templateName = QStringLiteral("default"), QString* errorOut = nullptr);

	//! Extract a track's instrument, sound shaping, and FX chain into a reusable .preset.yaml file
	static bool savePresetFromTrack(const QString& projectDir, const QString& trackSlug,
		const QString& presetName, bool installGlobal, QString* outPresetPath = nullptr,
		QString* errorOut = nullptr);

	//! Install an existing .preset.yaml file into the global user preset library
	static bool installPresetGlobally(const QString& presetFilePath, QString* outInstalledPath = nullptr,
		QString* errorOut = nullptr);

	//! Return path to the global Codepositor user presets directory
	static QString globalPresetsDir();

	//! Return path to the global Codepositor user samples directory
	static QString globalSamplesDir();

	//! Inspect a project directory and build a compact summary
	static ProjectSummary inspectProject(const QString& projectPath);

	//! Render a YAML::Node as compact YAML (default) or JSON
	static QString serializeOutput(const YAML::Node& node, OutputFormat format);

	//! Compile a single clip YAML file into a <midiclip>/<automationclip>/<sampleclip> QDomElement
	static QDomElement compileClipFileToDom(const QString& projectRoot, const QString& clipFilePath,
		const QString& trackType, const TimeSig& sig, QDomDocument& doc,
		std::vector<YamlDiagnostic>& diagnostics);

	//! Compile a single track.yaml + clips directory into a <track> QDomElement
	static QDomElement compileTrackDirToDom(const QString& projectRoot, const QString& trackDirPath,
		const TimeSig& sig, QDomDocument& doc, std::vector<YamlDiagnostic>& diagnostics);

	//! Compile a single mixer channel YAML file into a <mixerchannel> QDomElement
	static QDomElement compileMixerChannelToDom(const QString& projectRoot, const QString& channelFilePath,
		QDomDocument& doc, std::vector<YamlDiagnostic>& diagnostics);

	//! Write UI layout state to .codepositor-ui.yaml
	static bool writeUiStateFile(const QString& projectDir, const QDomDocument& doc, QString* errorOut = nullptr);

	//! Apply swing and humanization directly to a MIDI clip YAML file
	static bool applyGrooveToClipFile(const QString& clipFilePath, double swing, double humanizeTimingMs,
		int humanizeVel, double bpm, const QString& swingGrid, unsigned int seed, int* notesModifiedOut = nullptr,
		QString* errorOut = nullptr);

	//! Return the full bundled/default SKILL.md agent guide text
	static QString defaultAgentSkillText();

	//! List all automatable semantic targets in a loaded Song (optionally filtered by track slug or mixer index/slug)
	static std::vector<AutomationTargetInfo> listAutomationTargets(Song* song,
		const QStringList& trackSlugs = QStringList(), const QString& filter = QString());

	//! Resolve a canonical semantic automation target path to a live AutomatableModel* in a loaded Song
	static AutomatableModel* resolveAutomationTargetInSong(Song* song,
		const QStringList& trackSlugs, const QString& semanticTarget);
};

} // namespace lmms

#endif // LMMS_PROJECT_YAML_FORMAT_H
