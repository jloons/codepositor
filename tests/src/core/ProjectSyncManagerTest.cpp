/*
 * ProjectSyncManagerTest.cpp - Unit tests for granular YAML reconciliation & track teardown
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

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include "Engine.h"
#include "MidiClip.h"
#include "ProjectYamlFormat.h"
#include "Song.h"
#include "Track.h"

class ProjectSyncManagerTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		lmms::Engine::init(true);
	}

	void cleanupTestCase()
	{
		lmms::Engine::destroy();
	}

	void granularReconcileClipAndTrackDeletion()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath("sync-song");
		QVERIFY(ProjectYamlFormat::scaffoldProject(projDir, "Sync Song"));

		Song* song = Engine::getSong();
		QVERIFY(song != nullptr);

		// Load YAML project natively into Song
		song->loadProject(projDir);
		QCOMPARE(song->tracks().size(), std::size_t{1});

		ProjectSyncManager sync(song);
		sync.setAutoSaveEnabled(false);
		sync.startWatching(projDir);
		QVERIFY(sync.isWatching());

		// 1. Modify clip YAML externally (add a 7th note) -> granular reconcile updates clip in-place
		const QString clipFile = QDir(projDir).filePath("tracks/01_synth/clips/01_intro.yaml");
		{
			QFile f(clipFile);
			QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
			f.write("name: Intro\n"
					"kind: midi\n"
					"position: \"1:1\"\n"
					"length: \"2b\"\n"
					"notes:\n"
					"  - { at: \"1:1\", note: C4, len: \"1/4\" }\n"
					"  - { at: \"1:2\", note: G4, len: \"1/4\" }\n");
		}
		QVERIFY(sync.reconcileFromDisk({clipFile}));
		QCOMPARE(song->tracks().size(), std::size_t{1});
		auto* mc = dynamic_cast<MidiClip*>(song->tracks()[0]->getClips()[0]);
		QVERIFY(mc != nullptr);
		QCOMPARE(mc->notes().size(), std::size_t{2});

		// 2. Write broken YAML -> granular reconcile rejects without crashing or corrupting live clip
		{
			QFile f(clipFile);
			QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
			f.write("name: Broken\nkind: midi\nnotes:\n  - { at: \"1:1\", note: INVALID_NOTE, len: \"1/4\" }\n");
		}
		QVERIFY(!sync.reconcileFromDisk({clipFile}));
		QCOMPARE(mc->notes().size(), std::size_t{2});

		// 3. Delete track directory on disk -> granular reconcile removes track cleanly
		QVERIFY(QDir(QDir(projDir).filePath("tracks/01_synth")).removeRecursively());
		QVERIFY(sync.reconcileFromDisk({QDir(projDir).filePath("tracks/01_synth/track.yaml")}));
		QCOMPARE(song->tracks().size(), std::size_t{0});
	}
};

QTEST_GUILESS_MAIN(ProjectSyncManagerTest)
#include "ProjectSyncManagerTest.moc"
