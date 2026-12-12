/*
 * ProjectSyncManager.h - Granular bidirectional YAML project sync & UI reconciler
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

#ifndef LMMS_PROJECT_SYNC_MANAGER_H
#define LMMS_PROJECT_SYNC_MANAGER_H

#include <map>
#include <set>
#include <vector>

#include <QByteArray>
#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "ProjectYamlFormat.h"
#include "lmms_export.h"

namespace lmms
{

class Song;
class Track;

class LMMS_EXPORT ProjectSyncManager : public QObject
{
	Q_OBJECT
public:
	explicit ProjectSyncManager(Song* song, QObject* parent = nullptr);
	~ProjectSyncManager() override = default;

	//! Start watching a Codepositor YAML project directory
	void startWatching(const QString& projectDir);

	//! Stop watching the current project directory
	void stopWatching();

	bool isWatching() const { return !m_projectRoot.isEmpty(); }
	QString watchedProjectRoot() const { return m_projectRoot; }

	//! Enable or disable Figma/VS Code style debounced auto-save on GUI model edits
	void setAutoSaveEnabled(bool enabled) { m_autoSaveEnabled = enabled; }
	bool autoSaveEnabled() const { return m_autoSaveEnabled; }

	//! Notify sync manager that GUI has unsaved local edits (triggers debounced save)
	void notifyLocalEdit();

	//! Perform an immediate granular reconciliation from disk into the live Song
	bool reconcileFromDisk(const QStringList& changedFiles = QStringList());

	//! Resolve a conflict by keeping the current in-memory GUI state and writing it to disk
	bool keepLocalAndWrite();

	//! Perform a granular incremental write of only modified/deleted YAML files against the baseline snapshot
	bool writeIncrementalFromDataFile(const DataFile& dataFile, QStringList* outWritten = nullptr,
		QStringList* outRemoved = nullptr);

	//! Refresh the in-memory baseline snapshot from an explicit DataFile (no disk writes)
	void refreshBaselineFromDataFile(const DataFile& dataFile);

	//! Safely detach any open editors (PianoRoll, AutomationEditor) & remove a Track + its windows (incl. ZynAddSubFX/VST)
	static void safelyRemoveTrackWithDependentWindows(Song* song, Track* track);

signals:
	void diagnosticsChanged(const std::vector<lmms::YamlDiagnostic>& diagnostics);
	void externalSyncApplied(const QStringList& updatedPaths);
	void conflictDetected(const QStringList& conflictingFiles);

private slots:
	void onWatchedFileChanged(const QString& path);
	void onWatchedDirectoryChanged(const QString& path);
	void processPendingExternalChanges();
	void performAutoSave();

private:
	void registerWatchPathsRecursive(const QString& rootDir);
	void snapshotDiskHashes();
	static QByteArray hashFile(const QString& path);
	bool isIgnoredPath(const QString& absPath) const;

	bool reconcileSingleClip(const QString& trackSlug, const QString& clipFile);
	bool reconcileTrack(const QString& trackSlug);
	bool reconcileMixerChannel(const QString& channelFile);
	bool reconcileProjectManifest();

	Track* findTrackBySlug(const QString& slug) const;
	void captureBaselineFromSong();

	Song* m_song = nullptr;
	QString m_projectRoot;
	QFileSystemWatcher m_watcher;
	QTimer m_externalDebounce;
	QTimer m_autoSaveDebounce;

	bool m_autoSaveEnabled = true;
	bool m_writingToDisk = false;
	bool m_applyingExternal = false;
	bool m_hasPendingLocalEdit = false;

	std::map<QString, QByteArray> m_knownHashes;
	std::map<QString, QByteArray> m_baselineFiles;
	std::set<QString> m_pendingExternalFiles;
	bool m_pendingDirRescan = false;
};

} // namespace lmms

#endif // LMMS_PROJECT_SYNC_MANAGER_H
