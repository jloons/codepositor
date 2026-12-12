/*
 * ProjectSyncManager.cpp - Granular bidirectional YAML project sync & UI reconciler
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

#include "ProjectSyncManager.h"

#include <algorithm>

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>

#include "AudioEngine.h"
#include "AutomationClip.h"
#include "AutomationEditor.h"
#include "Clip.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "MixerView.h"
#include "MusicalNotation.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackView.h"

namespace lmms
{

namespace
{

constexpr int DebounceMs = 200;
constexpr int AutoSaveDebounceMs = 400;

QString trackSlugForTrack(const Track* track, int oneBasedIndex)
{
	const QString base = MusicalNotation::slugify(track->name(), QStringLiteral("track"));
	return QStringLiteral("%1_%2").arg(oneBasedIndex, 2, 10, QLatin1Char('0')).arg(base);
}

} // namespace

ProjectSyncManager::ProjectSyncManager(Song* song, QObject* parent)
	: QObject(parent)
	, m_song(song)
{
	m_externalDebounce.setSingleShot(true);
	m_externalDebounce.setInterval(DebounceMs);
	connect(&m_externalDebounce, &QTimer::timeout, this, &ProjectSyncManager::processPendingExternalChanges);

	m_autoSaveDebounce.setSingleShot(true);
	m_autoSaveDebounce.setInterval(AutoSaveDebounceMs);
	connect(&m_autoSaveDebounce, &QTimer::timeout, this, &ProjectSyncManager::performAutoSave);

	connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &ProjectSyncManager::onWatchedFileChanged);
	connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &ProjectSyncManager::onWatchedDirectoryChanged);
}

void ProjectSyncManager::startWatching(const QString& projectDir)
{
	stopWatching();
	if (!ProjectYamlFormat::isProjectPath(projectDir)) { return; }

	m_projectRoot = ProjectYamlFormat::resolveProjectRoot(projectDir);
	registerWatchPathsRecursive(m_projectRoot);
	snapshotDiskHashes();
	captureBaselineFromSong();
}

void ProjectSyncManager::stopWatching()
{
	m_externalDebounce.stop();
	m_autoSaveDebounce.stop();
	if (!m_watcher.files().isEmpty()) { m_watcher.removePaths(m_watcher.files()); }
	if (!m_watcher.directories().isEmpty()) { m_watcher.removePaths(m_watcher.directories()); }
	m_projectRoot.clear();
	m_knownHashes.clear();
	m_baselineFiles.clear();
	m_pendingExternalFiles.clear();
	m_pendingDirRescan = false;
	m_hasPendingLocalEdit = false;
}

bool ProjectSyncManager::isIgnoredPath(const QString& absPath) const
{
	const QString rel = QDir(m_projectRoot).relativeFilePath(absPath);
	return rel.startsWith(QStringLiteral(".git"))
		|| rel.startsWith(QStringLiteral(".codepositor-cache"))
		|| rel == QString::fromLatin1(ProjectYamlFormat::UiStateFileName)
		|| rel.endsWith(QStringLiteral(".bak"))
		|| rel.endsWith(QStringLiteral(".tmp"));
}

QByteArray ProjectSyncManager::hashFile(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) { return {}; }
	QCryptographicHash h(QCryptographicHash::Sha256);
	h.addData(&f);
	return h.result();
}

void ProjectSyncManager::registerWatchPathsRecursive(const QString& rootDir)
{
	if (!QDir(rootDir).exists()) { return; }
	m_watcher.addPath(rootDir);

	QDirIterator dirIt(rootDir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
	while (dirIt.hasNext())
	{
		const QString d = dirIt.next();
		if (!isIgnoredPath(d)) { m_watcher.addPath(d); }
	}

	QDirIterator fileIt(rootDir, {QStringLiteral("*.yaml"), QStringLiteral("*.yml")},
		QDir::Files, QDirIterator::Subdirectories);
	while (fileIt.hasNext())
	{
		const QString f = fileIt.next();
		if (!isIgnoredPath(f)) { m_watcher.addPath(f); }
	}
}

void ProjectSyncManager::snapshotDiskHashes()
{
	m_knownHashes.clear();
	QDirIterator fileIt(m_projectRoot, {QStringLiteral("*.yaml"), QStringLiteral("*.yml")},
		QDir::Files, QDirIterator::Subdirectories);
	while (fileIt.hasNext())
	{
		const QString f = fileIt.next();
		if (!isIgnoredPath(f))
		{
			m_knownHashes[f] = hashFile(f);
		}
	}
}

void ProjectSyncManager::notifyLocalEdit()
{
	if (!isWatching() || m_applyingExternal || !m_autoSaveEnabled) { return; }
	m_hasPendingLocalEdit = true;
	m_autoSaveDebounce.start();
}

void ProjectSyncManager::captureBaselineFromSong()
{
	if (!m_song || m_projectRoot.isEmpty()) { return; }
	DataFile df(DataFile::Type::SongProject);
	m_song->tempoModel().saveSettings(df, df.head(), QStringLiteral("bpm"));
	m_song->getTimeSigModel().saveSettings(df, df.head(), QStringLiteral("timesig"));
	m_song->masterVolumeModel().saveSettings(df, df.head(), QStringLiteral("mastervol"));
	m_song->masterPitchModel().saveSettings(df, df.head(), QStringLiteral("masterpitch"));
	m_song->saveState(df, df.content());
	if (Mixer* mixer = Engine::mixer())
	{
		mixer->saveState(df, df.content());
	}
	ProjectYamlFormat::serializeDataFileToVirtualFiles(df, m_projectRoot, m_baselineFiles);
}

void ProjectSyncManager::refreshBaselineFromDataFile(const DataFile& dataFile)
{
	if (m_projectRoot.isEmpty()) { return; }
	ProjectYamlFormat::serializeDataFileToVirtualFiles(dataFile, m_projectRoot, m_baselineFiles);
}

bool ProjectSyncManager::writeIncrementalFromDataFile(const DataFile& dataFile,
	QStringList* outWritten, QStringList* outRemoved)
{
	if (m_projectRoot.isEmpty()) { return false; }

	const bool prevWriting = m_writingToDisk;
	m_writingToDisk = true;

	QStringList written;
	QStringList removed;
	const bool ok = ProjectYamlFormat::writeProjectIncremental(
		dataFile, m_projectRoot, m_baselineFiles, &written, &removed, nullptr, true);

	if (ok)
	{
		const QDir rootDir(m_projectRoot);
		for (const QString& rel : written)
		{
			const QString abs = rootDir.filePath(rel);
			m_knownHashes[abs] = hashFile(abs);
			if (QFileInfo::exists(abs) && !isIgnoredPath(abs) && !m_watcher.files().contains(abs))
			{
				m_watcher.addPath(abs);
			}
			const QString parentDir = QFileInfo(abs).absolutePath();
			if (QDir(parentDir).exists() && !isIgnoredPath(parentDir) && !m_watcher.directories().contains(parentDir))
			{
				m_watcher.addPath(parentDir);
			}
		}
		for (const QString& rel : removed)
		{
			const QString abs = rootDir.filePath(rel);
			m_knownHashes.erase(abs);
			if (m_watcher.files().contains(abs)) { m_watcher.removePath(abs); }
		}
	}

	m_writingToDisk = prevWriting;
	if (outWritten) { *outWritten = written; }
	if (outRemoved) { *outRemoved = removed; }
	return ok;
}

void ProjectSyncManager::performAutoSave()
{
	if (!isWatching() || !m_song || m_applyingExternal || !m_hasPendingLocalEdit) { return; }

	m_writingToDisk = true;
	m_hasPendingLocalEdit = false;

	m_song->saveProjectFile(m_projectRoot, false);

	m_writingToDisk = false;
}

bool ProjectSyncManager::keepLocalAndWrite()
{
	if (!isWatching() || !m_song) { return false; }
	m_hasPendingLocalEdit = true;
	performAutoSave();
	return true;
}

void ProjectSyncManager::onWatchedFileChanged(const QString& path)
{
	if (m_writingToDisk || m_applyingExternal || isIgnoredPath(path)) { return; }

	// Re-add path if editor replaced it atomically via rename
	if (QFileInfo::exists(path) && !m_watcher.files().contains(path))
	{
		m_watcher.addPath(path);
	}

	const QByteArray newHash = hashFile(path);
	const auto prev = m_knownHashes.find(path);
	if (prev != m_knownHashes.end() && prev->second == newHash)
	{
		return; // Echo suppression: content unchanged
	}

	m_pendingExternalFiles.insert(path);
	m_externalDebounce.start();
}

void ProjectSyncManager::onWatchedDirectoryChanged(const QString& path)
{
	if (m_writingToDisk || m_applyingExternal || isIgnoredPath(path)) { return; }

	registerWatchPathsRecursive(m_projectRoot);
	m_pendingDirRescan = true;
	m_externalDebounce.start();
}

void ProjectSyncManager::processPendingExternalChanges()
{
	if (!isWatching() || !m_song) { return; }

	QStringList changedFiles;
	for (const QString& f : m_pendingExternalFiles) { changedFiles.append(f); }
	m_pendingExternalFiles.clear();

	if (m_pendingDirRescan)
	{
		m_pendingDirRescan = false;
		// Detect added, modified, or deleted YAML files across the tree
		std::set<QString> currentFiles;
		QDirIterator it(m_projectRoot, {QStringLiteral("*.yaml"), QStringLiteral("*.yml")},
			QDir::Files, QDirIterator::Subdirectories);
		while (it.hasNext())
		{
			const QString f = it.next();
			if (isIgnoredPath(f)) { continue; }
			currentFiles.insert(f);
			const QByteArray h = hashFile(f);
			const auto prev = m_knownHashes.find(f);
			if (prev == m_knownHashes.end() || prev->second != h)
			{
				if (!changedFiles.contains(f)) { changedFiles.append(f); }
			}
		}
		for (const auto& [oldPath, _] : m_knownHashes)
		{
			if (currentFiles.count(oldPath) == 0 && !changedFiles.contains(oldPath))
			{
				changedFiles.append(oldPath);
			}
		}
	}

	if (changedFiles.isEmpty()) { return; }

	// Simultaneous edit conflict check (Figma/VS Code style)
	if (m_hasPendingLocalEdit)
	{
		emit conflictDetected(changedFiles);
		return;
	}

	reconcileFromDisk(changedFiles);
}

void ProjectSyncManager::safelyRemoveTrackWithDependentWindows(Song* song, Track* track)
{
	if (!song || !track) { return; }

	// 1. Detach PianoRoll and AutomationEditor if they are displaying any clip of this track
	if (auto* gui = gui::getGUI())
	{
		if (auto* pr = gui->pianoRoll())
		{
			const MidiClip* curMidi = pr->currentMidiClip();
			for (const Clip* c : track->getClips())
			{
				if (c == curMidi)
				{
					pr->setCurrentMidiClip(nullptr);
					break;
				}
			}
		}
		if (auto* ae = gui->automationEditor())
		{
			const AutomationClip* curAuto = ae->currentClip();
			for (const Clip* c : track->getClips())
			{
				if (c == curAuto)
				{
					ae->setCurrentClip(nullptr);
					break;
				}
			}
		}

		// 2. Remove TrackView through SongEditor so InstrumentTrackView destructor closes
		//    InstrumentTrackWindow, MidiCCRackView, EffectControlDialogs, and RemotePlugin GUIs (ZynAddSubFX/VST)
		if (auto* se = gui->songEditor(); se && se->m_editor)
		{
			for (gui::TrackView* tv : se->m_editor->trackViews())
			{
				if (tv && tv->getTrack() == track)
				{
					se->m_editor->deleteTrackView(tv);
					break;
				}
			}
		}
	}

	// 3. Remove and delete the Track model itself (destroying Instrument -> RemotePlugin)
	song->removeTrack(track);
	delete track;
}

Track* ProjectSyncManager::findTrackBySlug(const QString& slug) const
{
	if (!m_song) { return nullptr; }
	const auto& tracks = m_song->tracks();

	// 1. Direct match by name-based slug or track order from project.yaml
	const QDir tracksDir(QDir(m_projectRoot).filePath(QStringLiteral("tracks")));
	QStringList orderedSlugs;
	const QString manifestPath = QDir(m_projectRoot).filePath(QString::fromLatin1(ProjectYamlFormat::RootManifestName));
	if (QFileInfo::exists(manifestPath))
	{
		QFile mf(manifestPath);
		if (mf.open(QIODevice::ReadOnly | QIODevice::Text))
		{
			const QString content = QString::fromUtf8(mf.readAll());
			bool inTracks = false;
			for (const QString& rawLine : content.split(QLatin1Char('\n')))
			{
				const QString trimmed = rawLine.trimmed();
				if (trimmed == QStringLiteral("tracks:")) { inTracks = true; continue; }
				if (inTracks)
				{
					if (trimmed.startsWith(QStringLiteral("- ")))
					{
						orderedSlugs.append(trimmed.mid(2).trimmed().remove(QLatin1Char('"')).remove(QLatin1Char('\'')));
					}
					else if (!trimmed.isEmpty() && !trimmed.startsWith(QLatin1Char('#')))
					{
						inTracks = false;
					}
				}
			}
		}
	}

	const int orderedIdx = orderedSlugs.indexOf(slug);
	if (orderedIdx >= 0 && static_cast<std::size_t>(orderedIdx) < tracks.size())
	{
		return tracks[static_cast<std::size_t>(orderedIdx)];
	}

	// 2. Fallback: match by track name slug or numeric NN_ prefix
	for (std::size_t i = 0; i < tracks.size(); ++i)
	{
		if (trackSlugForTrack(tracks[i], static_cast<int>(i + 1)) == slug
			|| MusicalNotation::slugify(tracks[i]->name()) == slug)
		{
			return tracks[i];
		}
	}

	const int underscorePos = slug.indexOf(QLatin1Char('_'));
	if (underscorePos > 0)
	{
		bool okNum = false;
		const int oneBased = slug.left(underscorePos).toInt(&okNum);
		if (okNum && oneBased >= 1 && static_cast<std::size_t>(oneBased) <= tracks.size())
		{
			return tracks[static_cast<std::size_t>(oneBased - 1)];
		}
	}
	return nullptr;
}

bool ProjectSyncManager::reconcileSingleClip(const QString& trackSlug, const QString& clipFile)
{
	Track* track = findTrackBySlug(trackSlug);
	if (!track) { return false; }

	const QString clipStem = QFileInfo(clipFile).completeBaseName();

	// Handle clip deletion
	if (!QFileInfo::exists(clipFile))
	{
		for (Clip* c : track->getClips())
		{
			const QString cSlug = MusicalNotation::slugify(c->name());
			if (clipStem.endsWith(cSlug) || cSlug == clipStem)
			{
				if (auto* gui = gui::getGUI())
				{
					if (gui->pianoRoll() && gui->pianoRoll()->currentMidiClip() == c)
					{
						gui->pianoRoll()->setCurrentMidiClip(nullptr);
					}
					if (gui->automationEditor() && gui->automationEditor()->currentClip() == c)
					{
						gui->automationEditor()->setCurrentClip(nullptr);
					}
				}
				track->removeClip(c);
				delete c;
				return true;
			}
		}
		return false;
	}

	// Compile single clip YAML
	std::vector<YamlDiagnostic> diags;
	QDomDocument doc(QStringLiteral("clip-unit"));
	const TimeSig sig(m_song->getTimeSigModel().getNumerator(), m_song->getTimeSigModel().getDenominator());
	QString trackType = QStringLiteral("instrument");
	if (track->type() == Track::Type::Automation) { trackType = QStringLiteral("automation"); }
	else if (track->type() == Track::Type::Sample) { trackType = QStringLiteral("sample"); }
	else if (track->type() == Track::Type::Pattern) { trackType = QStringLiteral("pattern"); }

	QDomElement clipEl = ProjectYamlFormat::compileClipFileToDom(
		m_projectRoot, clipFile, trackType, sig, doc, diags);
	emit diagnosticsChanged(diags);
	if (clipEl.isNull()) { return false; }

	// If reconciling an automation clip live, resolve semantic targets directly against live Song models
	if (track->type() == Track::Type::Automation)
	{
		clipEl.removeAttribute(QStringLiteral("_source_file"));
		QStringList liveSlugs;
		const auto& allTracks = m_song->tracks();
		for (std::size_t i = 0; i < allTracks.size(); ++i)
		{
			liveSlugs.append(trackSlugForTrack(allTracks[i], static_cast<int>(i + 1)));
		}
		for (QDomElement obj = clipEl.firstChildElement(QStringLiteral("object"));
			!obj.isNull();
			obj = obj.nextSiblingElement(QStringLiteral("object")))
		{
			if (!obj.hasAttribute(QStringLiteral("semantic_target"))) { continue; }
			const QString sem = obj.attribute(QStringLiteral("semantic_target"));
			if (AutomatableModel* m = ProjectYamlFormat::resolveAutomationTargetInSong(m_song, liveSlugs, sem))
			{
				obj.setAttribute(QStringLiteral("id"), m->id());
			}
			obj.removeAttribute(QStringLiteral("semantic_target"));
		}
	}

	const QString targetName = clipEl.attribute(QStringLiteral("name"));
	Clip* existing = nullptr;
	for (Clip* c : track->getClips())
	{
		if (c->name() == targetName || clipStem.endsWith(MusicalNotation::slugify(c->name())))
		{
			existing = c;
			break;
		}
	}

	if (existing)
	{
		existing->restoreState(clipEl);
	}
	else
	{
		Clip* created = track->createClip(clipEl.attribute(QStringLiteral("pos")).toInt());
		if (created) { created->restoreState(clipEl); }
	}
	if (track->type() == Track::Type::Automation)
	{
		AutomationClip::resolveAllIDs();
	}
	m_song->updateLength();
	return true;
}

bool ProjectSyncManager::reconcileTrack(const QString& trackSlug)
{
	const QString trackDir = QDir(m_projectRoot).filePath(QStringLiteral("tracks/") + trackSlug);
	const QString trackFile = QDir(trackDir).filePath(QStringLiteral("track.yaml"));
	Track* existing = findTrackBySlug(trackSlug);

	// Track deleted on disk -> safely tear down track + all dependent windows
	if (!QFileInfo::exists(trackFile))
	{
		if (existing)
		{
			safelyRemoveTrackWithDependentWindows(m_song, existing);
			m_song->updateLength();
			return true;
		}
		return false;
	}

	std::vector<YamlDiagnostic> diags;
	QDomDocument doc(QStringLiteral("track-unit"));
	const TimeSig sig(m_song->getTimeSigModel().getNumerator(), m_song->getTimeSigModel().getDenominator());
	QDomElement trackEl = ProjectYamlFormat::compileTrackDirToDom(m_projectRoot, trackDir, sig, doc, diags);
	emit diagnosticsChanged(diags);
	if (trackEl.isNull()) { return false; }

	if (existing)
	{
		existing->restoreState(trackEl);
	}
	else
	{
		Track::create(trackEl, m_song);
	}
	m_song->updateLength();
	return true;
}

bool ProjectSyncManager::reconcileMixerChannel(const QString& channelFile)
{
	if (!QFileInfo::exists(channelFile))
	{
		if (auto* gui = gui::getGUI(); gui && gui->mixerView())
		{
			gui->mixerView()->refreshDisplay();
		}
		return true;
	}

	std::vector<YamlDiagnostic> diags;
	QDomDocument doc(QStringLiteral("mixer-unit"));
	QDomElement chEl = ProjectYamlFormat::compileMixerChannelToDom(m_projectRoot, channelFile, doc, diags);
	emit diagnosticsChanged(diags);
	if (chEl.isNull()) { return false; }

	const int num = chEl.attribute(QStringLiteral("num")).toInt();
	auto* mixer = Engine::mixer();
	if (!mixer) { return false; }

	while (static_cast<int>(mixer->numChannels()) <= num)
	{
		mixer->createChannel();
	}
	if (auto* ch = mixer->mixerChannel(num))
	{
		ch->m_volumeModel.loadSettings(chEl, QStringLiteral("volume"));
		ch->m_muteModel.loadSettings(chEl, QStringLiteral("muted"));
		ch->m_soloModel.loadSettings(chEl, QStringLiteral("soloed"));
		ch->m_name = chEl.attribute(QStringLiteral("name"));
		if (const QDomElement fx = chEl.firstChildElement(QStringLiteral("fxchain")); !fx.isNull())
		{
			ch->m_fxChain.restoreState(fx);
		}

		// Reconcile mixer sends (Master channel 0 cannot have outgoing sends)
		if (num > 0)
		{
			std::map<int, float> desiredSends;
			for (QDomElement s = chEl.firstChildElement(QStringLiteral("send"));
				!s.isNull();
				s = s.nextSiblingElement(QStringLiteral("send")))
			{
				const int dst = s.attribute(QStringLiteral("channel"), QStringLiteral("0")).toInt();
				const float amt = s.attribute(QStringLiteral("amount"), QStringLiteral("1.0")).toFloat();
				if (dst != num && dst >= 0) { desiredSends[dst] = amt; }
			}
			for (const auto& [dst, _] : desiredSends)
			{
				while (static_cast<int>(mixer->numChannels()) <= dst) { mixer->createChannel(); }
			}
			std::vector<MixerRoute*> toRemove;
			for (MixerRoute* route : ch->m_sends)
			{
				if (route && desiredSends.count(route->receiverIndex()) == 0)
				{
					toRemove.push_back(route);
				}
			}
			for (MixerRoute* route : toRemove)
			{
				mixer->deleteChannelSend(route);
			}
			for (const auto& [dst, amt] : desiredSends)
			{
				if (auto* existingModel = mixer->channelSendModel(num, dst))
				{
					existingModel->setValue(amt);
				}
				else if (!mixer->isInfiniteLoop(num, dst))
				{
					mixer->createChannelSend(num, dst, amt);
				}
			}
		}
	}

	if (auto* gui = gui::getGUI(); gui && gui->mixerView())
	{
		gui->mixerView()->refreshDisplay();
	}
	return true;
}

bool ProjectSyncManager::reconcileProjectManifest()
{
	const QString manifestPath = QDir(m_projectRoot).filePath(QString::fromLatin1(ProjectYamlFormat::RootManifestName));
	const YamlCompileResult res = ProjectYamlFormat::compileProject(m_projectRoot, false);
	emit diagnosticsChanged(res.diagnostics);
	if (!res.ok) { return false; }

	QDomDocument doc;
	if (!doc.setContent(res.compiledXml)) { return false; }
	const QDomElement head = doc.documentElement().firstChildElement(QStringLiteral("head"));
	if (!head.isNull())
	{
		m_song->tempoModel().loadSettings(head, QStringLiteral("bpm"));
		m_song->getTimeSigModel().loadSettings(head, QStringLiteral("timesig"));
		m_song->setMasterVolume(head.attribute(QStringLiteral("mastervol"), QStringLiteral("100")).toInt());
		m_song->setMasterPitch(head.attribute(QStringLiteral("masterpitch"), QStringLiteral("0")).toInt());
	}

	// Detect deleted track directories and tear them down cleanly
	const QDir tracksDir(QDir(m_projectRoot).filePath(QStringLiteral("tracks")));
	std::set<QString> diskSlugs;
	for (const QString& d : tracksDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
	{
		if (QFileInfo::exists(tracksDir.filePath(d + QStringLiteral("/track.yaml"))))
		{
			diskSlugs.insert(d);
		}
	}

	std::vector<Track*> toRemove;
	const auto& liveTracks = m_song->tracks();
	for (std::size_t i = 0; i < liveTracks.size(); ++i)
	{
		const QString slug = trackSlugForTrack(liveTracks[i], static_cast<int>(i + 1));
		if (diskSlugs.count(slug) == 0 && diskSlugs.count(MusicalNotation::slugify(liveTracks[i]->name())) == 0)
		{
			toRemove.push_back(liveTracks[i]);
		}
	}
	for (Track* t : toRemove)
	{
		safelyRemoveTrackWithDependentWindows(m_song, t);
	}

	// Ensure any newly added tracks are created
	for (const QString& slug : diskSlugs)
	{
		if (!findTrackBySlug(slug))
		{
			reconcileTrack(slug);
		}
	}

	m_song->updateLength();
	return true;
}

bool ProjectSyncManager::reconcileFromDisk(const QStringList& changedFiles)
{
	if (!isWatching() || !m_song) { return false; }

	m_applyingExternal = true;
	Engine::projectJournal()->setJournalling(false);
	Engine::audioEngine()->requestChangeInModel();

	bool anyApplied = false;
	QStringList appliedPaths;

	if (changedFiles.isEmpty())
	{
		anyApplied = reconcileProjectManifest();
		if (anyApplied) { appliedPaths.append(QString::fromLatin1(ProjectYamlFormat::RootManifestName)); }
	}
	else
	{
		// Stage 1 pre-validate all existing changed files before mutating live Song
		std::vector<YamlDiagnostic> allDiags;
		for (const QString& absFile : changedFiles)
		{
			if (!QFileInfo::exists(absFile)) { continue; }
			const YamlCompileResult unit = ProjectYamlFormat::compileFile(m_projectRoot, absFile);
			allDiags.insert(allDiags.end(), unit.diagnostics.begin(), unit.diagnostics.end());
		}

		const bool hasErrors = std::any_of(allDiags.begin(), allDiags.end(),
			[](const YamlDiagnostic& d) { return d.severity == YamlDiagnostic::Severity::Error; });
		if (hasErrors)
		{
			emit diagnosticsChanged(allDiags);
			Engine::audioEngine()->doneChangeInModel();
			Engine::projectJournal()->setJournalling(true);
			m_applyingExternal = false;
			return false;
		}

		for (const QString& absFile : changedFiles)
		{
			const QString rel = QDir(m_projectRoot).relativeFilePath(absFile);
			if (rel == QString::fromLatin1(ProjectYamlFormat::RootManifestName))
			{
				if (reconcileProjectManifest()) { anyApplied = true; appliedPaths.append(rel); }
			}
			else if (rel.startsWith(QStringLiteral("mixer/")))
			{
				if (reconcileMixerChannel(absFile)) { anyApplied = true; appliedPaths.append(rel); }
			}
			else if (rel.startsWith(QStringLiteral("tracks/")))
			{
				const QStringList parts = rel.split(QLatin1Char('/'));
				if (parts.size() >= 3 && parts[2] == QStringLiteral("track.yaml"))
				{
					if (reconcileTrack(parts[1])) { anyApplied = true; appliedPaths.append(rel); }
				}
				else if (parts.size() >= 4 && parts[2] == QStringLiteral("clips"))
				{
					if (reconcileSingleClip(parts[1], absFile)) { anyApplied = true; appliedPaths.append(rel); }
				}
			}
		}
	}

	Engine::audioEngine()->doneChangeInModel();
	Engine::projectJournal()->setJournalling(true);
	snapshotDiskHashes();
	if (anyApplied)
	{
		captureBaselineFromSong();
	}
	m_applyingExternal = false;

	if (anyApplied)
	{
		emit externalSyncApplied(appliedPaths);
	}
	return anyApplied;
}

} // namespace lmms
