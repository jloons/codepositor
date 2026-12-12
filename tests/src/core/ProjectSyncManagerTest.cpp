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
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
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

	void granularAutoSavePreservesUntouchedFilesAndReconcilesMixerSends()
	{
		using namespace lmms;

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString projDir = tmp.filePath("granular-save");
		QVERIFY(ProjectYamlFormat::scaffoldProject(projDir, QStringLiteral("Granular Song")));

		// Add custom comment & declarative swing to starter clip
		const QString clipFile = QDir(projDir).filePath("tracks/01_synth/clips/01_intro.yaml");
		{
			QFile f(clipFile);
			QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
			f.write("# Custom user comment\n"
					"name: Intro\n"
					"kind: midi\n"
					"position: \"1:1\"\n"
					"length: \"2b\"\n"
					"swing: 0.62\n"
					"notes:\n"
					"  - {at: \"1:1\", note: C4, len: \"1/8\"}\n"
					"  - {at: \"1:1.5\", note: Eb4, len: \"1/8\"}\n");
		}

		// Add a second track using audiofileprocessor referencing a local sample
		QDir(projDir).mkpath("samples");
		QFile dummySample(QDir(projDir).filePath("samples/kick.wav"));
		QVERIFY(dummySample.open(QIODevice::WriteOnly));
		dummySample.write("RIFF....WAVE");
		dummySample.close();

		Song* song = Engine::getSong();
		song->loadProject(projDir);
		QCOMPARE(song->tracks().size(), std::size_t{1});

		ProjectSyncManager sync(song);
		sync.setAutoSaveEnabled(false);
		sync.startWatching(projDir);

		// Helper to build a DataFile snapshot of current Song state
		auto buildSongDf = [&]() -> DataFile
		{
			DataFile df(DataFile::Type::SongProject);
			song->tempoModel().saveSettings(df, df.head(), QStringLiteral("bpm"));
			song->getTimeSigModel().saveSettings(df, df.head(), QStringLiteral("timesig"));
			song->masterVolumeModel().saveSettings(df, df.head(), QStringLiteral("mastervol"));
			song->masterPitchModel().saveSettings(df, df.head(), QStringLiteral("masterpitch"));
			song->saveState(df, df.content());
			Engine::mixer()->saveState(df, df.content());
			return df;
		};

		// 1. Modify ONLY track 1 volume -> ONLY tracks/01_synth/track.yaml should be written!
		auto* it = dynamic_cast<InstrumentTrack*>(song->tracks()[0]);
		QVERIFY(it != nullptr);
		it->volumeModel()->setValue(42.0f);

		QStringList written, removed;
		QVERIFY(sync.writeIncrementalFromDataFile(buildSongDf(), &written, &removed));
		QCOMPARE(written, QStringList{QStringLiteral("tracks/01_synth/track.yaml")});
		QVERIFY(removed.isEmpty());

		// Untouched clip must keep its custom comment and declarative swing!
		{
			QFile f(clipFile);
			QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
			const QString txt = QString::fromUtf8(f.readAll());
			QVERIFY(txt.contains(QStringLiteral("# Custom user comment")));
			QVERIFY(txt.contains(QStringLiteral("swing: 0.62")));
		}

		// 2. Modify tempo -> ONLY project.yaml should be written, and existing `key: C minor` preserved!
		song->tempoModel().setValue(108);
		written.clear();
		removed.clear();
		QVERIFY(sync.writeIncrementalFromDataFile(buildSongDf(), &written, &removed));
		QCOMPARE(written, QStringList{QStringLiteral("project.yaml")});
		QVERIFY(removed.isEmpty());
		{
			QFile pf(QDir(projDir).filePath("project.yaml"));
			QVERIFY(pf.open(QIODevice::ReadOnly | QIODevice::Text));
			const QString ptxt = QString::fromUtf8(pf.readAll());
			QVERIFY(ptxt.contains(QStringLiteral("bpm: 108")));
			QVERIFY(ptxt.contains(QStringLiteral("key: C minor")));
		}

		// 3. Delete clip in memory -> incremental save removes ONLY that clip file from disk!
		Clip* doomed = song->tracks()[0]->getClips()[0];
		song->tracks()[0]->removeClip(doomed);
		delete doomed;
		written.clear();
		removed.clear();
		QVERIFY(sync.writeIncrementalFromDataFile(buildSongDf(), &written, &removed));
		QVERIFY(written.isEmpty());
		QCOMPARE(removed, QStringList{QStringLiteral("tracks/01_synth/clips/01_intro.yaml")});
		QVERIFY(!QFileInfo::exists(clipFile));

		// 4. External mixer channel edit with sends -> live sync updates Mixer sends!
		const QString busFile = QDir(projDir).filePath("mixer/01_bus.yaml");
		{
			QFile mf(busFile);
			QVERIFY(mf.open(QIODevice::WriteOnly | QIODevice::Text));
			mf.write("index: 1\nname: Synths\nvolume: 0.85\nsends:\n  - {channel: 0, amount: 1.0}\n  - {channel: 2, amount: 0.35}\n");
		}
		QVERIFY(sync.reconcileFromDisk({busFile}));
		auto* sendTo2 = Engine::mixer()->channelSendModel(1, 2);
		QVERIFY(sendTo2 != nullptr);
		QVERIFY(std::abs(sendTo2->value() - 0.35f) < 0.01f);
	}
};

QTEST_GUILESS_MAIN(ProjectSyncManagerTest)
#include "ProjectSyncManagerTest.moc"
