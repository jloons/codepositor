/*
 * MusicalNotationTest.cpp - Unit tests for MusicalNotation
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

#include "MusicalNotation.h"

#include <QTemporaryFile>
#include <QtTest>

class MusicalNotationTest : public QObject
{
	Q_OBJECT
private slots:
	void parseAndFormatNotes()
	{
		using namespace lmms;

		QCOMPARE(MusicalNotation::parseNote("C4").value_or(-1), 60);
		QCOMPARE(MusicalNotation::parseNote("A4").value_or(-1), 69);
		QCOMPARE(MusicalNotation::parseNote("F#3").value_or(-1), 54);
		QCOMPARE(MusicalNotation::parseNote("Bb5").value_or(-1), 82);
		QCOMPARE(MusicalNotation::parseNote("C-1").value_or(-1), 0);
		QCOMPARE(MusicalNotation::parseNote("G9").value_or(-1), 127);
		QCOMPARE(MusicalNotation::parseNote("60").value_or(-1), 60);

		QVERIFY(!MusicalNotation::parseNote("H4").has_value());
		QVERIFY(!MusicalNotation::parseNote("128").has_value());
		QVERIFY(!MusicalNotation::parseNote("").has_value());

		QCOMPARE(MusicalNotation::formatNote(60), QStringLiteral("C4"));
		QCOMPARE(MusicalNotation::formatNote(69), QStringLiteral("A4"));
		QCOMPARE(MusicalNotation::formatNote(58, true), QStringLiteral("Bb3"));
	}

	void parseAndFormatPositionsAndDurations()
	{
		using namespace lmms;

		const TimeSig fourFour(4, 4);
		QCOMPARE(MusicalNotation::parsePosition("1:1", fourFour).value_or(-1), 0);
		QCOMPARE(MusicalNotation::parsePosition("1:2", fourFour).value_or(-1), 48);
		QCOMPARE(MusicalNotation::parsePosition("1:1.5", fourFour).value_or(-1), 24);
		QCOMPARE(MusicalNotation::parsePosition("2:1", fourFour).value_or(-1), 192);
		QCOMPARE(MusicalNotation::parsePosition("96t", fourFour).value_or(-1), 96);
		QCOMPARE(MusicalNotation::parsePosition("1/8", fourFour).value_or(-1), 24);

		QCOMPARE(MusicalNotation::parseDuration("4b", fourFour).value_or(-1), 768);
		QCOMPARE(MusicalNotation::parseDuration("1/4", fourFour).value_or(-1), 48);
		QCOMPARE(MusicalNotation::parseDuration("1/8", fourFour).value_or(-1), 24);
		QCOMPARE(MusicalNotation::parseDuration("1/8.", fourFour).value_or(-1), 36);
		QCOMPARE(MusicalNotation::parseDuration("1/8t", fourFour).value_or(-1), 16);
		QCOMPARE(MusicalNotation::parseDuration("1/16", fourFour).value_or(-1), 12);

		QCOMPARE(MusicalNotation::formatPosition(0, fourFour), QStringLiteral("1:1"));
		QCOMPARE(MusicalNotation::formatPosition(24, fourFour), QStringLiteral("1:1.5"));
		QCOMPARE(MusicalNotation::formatPosition(192, fourFour), QStringLiteral("2:1"));

		QCOMPARE(MusicalNotation::formatDuration(768, fourFour), QStringLiteral("4b"));
		QCOMPARE(MusicalNotation::formatDuration(48, fourFour), QStringLiteral("1/4"));
		QCOMPARE(MusicalNotation::formatDuration(24, fourFour), QStringLiteral("1/8"));
		QCOMPARE(MusicalNotation::formatDuration(16, fourFour), QStringLiteral("1/8t"));
	}

	void parseTimeSeconds()
	{
		using namespace lmms;

		QCOMPARE(MusicalNotation::parseTimeSeconds("16.5s").value_or(-1.0), 16.5);
		QCOMPARE(MusicalNotation::parseTimeSeconds("250ms").value_or(-1.0), 0.25);
		QCOMPARE(MusicalNotation::parseTimeSeconds("1:30").value_or(-1.0), 90.0);
		QCOMPARE(MusicalNotation::parseTimeSeconds("bar:5", 120.0).value_or(-1.0), 8.0);
	}

	void scaleAndChordTheory()
	{
		using namespace lmms;

		const auto scale = MusicalNotation::parseScale("F# dorian");
		QVERIFY(scale.has_value());
		QCOMPARE(scale->rootPitchClass, 6);
		QVERIFY(MusicalNotation::isNoteInScale(MusicalNotation::parseNote("F#4").value(), *scale));
		QVERIFY(MusicalNotation::isNoteInScale(MusicalNotation::parseNote("D#4").value(), *scale));
		QVERIFY(!MusicalNotation::isNoteInScale(MusicalNotation::parseNote("F4").value(), *scale));

		const auto chord = MusicalNotation::parseChord("Cmaj7", 4, 0);
		QVERIFY(chord.has_value());
		QCOMPARE(chord->midiNotes.size(), std::size_t{4});
		QCOMPARE(chord->midiNotes[0], 60);
		QCOMPARE(chord->midiNotes[1], 64);
		QCOMPARE(chord->midiNotes[2], 67);
		QCOMPARE(chord->midiNotes[3], 71);

		const auto inv1 = MusicalNotation::parseChord("Cmaj7", 4, 1);
		QVERIFY(inv1.has_value());
		QCOMPARE(inv1->midiNotes[0], 64);
		QCOMPARE(inv1->midiNotes[3], 72);
	}

	void parseSimpleMidiFile()
	{
		using namespace lmms;

		// Minimal SMF Type 0: 1 track, PPQN=480, one quarter-note C4 at tick 0
		const QByteArray smf = QByteArray::fromHex(
			"4d546864000000060000000101e0" // MThd, len=6, fmt=0, tracks=1, div=480
			"4d54726b0000000d"             // MTrk, len=13
			"00903c64"                     // delta=0, NoteOn ch0 C4 vel=100
			"8360803c00"                   // delta=480 (0x83 0x60), NoteOff ch0 C4
			"00ff2f00"                     // End of track
		);

		QTemporaryFile tmp;
		QVERIFY(tmp.open());
		tmp.write(smf);
		tmp.flush();

		const ImportedMidiFile midi = MusicalNotation::parseMidiFile(tmp.fileName());
		QVERIFY2(midi.error.isEmpty(), qPrintable(midi.error));
		QCOMPARE(midi.notes.size(), std::size_t{1});
		QCOMPARE(midi.notes[0].key, 60);
		QCOMPARE(midi.notes[0].pos, 0);
		QCOMPARE(midi.notes[0].len, 48); // quarter note = 48 LMMS ticks
	}

	void jazzChordsEnharmonicAndVoiceLeading()
	{
		using namespace lmms;

		const auto a7b9 = MusicalNotation::parseChord("A7b9", 3, 0);
		QVERIFY(a7b9.has_value());
		QVERIFY(a7b9->noteNames.contains(QStringLiteral("Bb4")));
		QVERIFY(!a7b9->noteNames.contains(QStringLiteral("A#4")));

		const auto a7alt = MusicalNotation::parseChord("A7alt", 3, 0);
		QVERIFY(a7alt.has_value());
		QVERIFY(a7alt->midiNotes.size() >= 5);

		const auto c69 = MusicalNotation::parseChord("C6/9", 4, 0);
		QVERIFY(c69.has_value());
		QCOMPARE(c69->midiNotes.size(), std::size_t{5});

		QString err;
		const auto prog = MusicalNotation::voiceLeadProgression(
			{QStringLiteral("Dm9"), QStringLiteral("G13"), QStringLiteral("Cmaj9"), QStringLiteral("A7b9")},
			48, 67, true, &err);
		QVERIFY2(err.isEmpty(), qPrintable(err));
		QCOMPARE(prog.size(), std::size_t{4});
		for (const auto& ch : prog)
		{
			QVERIFY(!ch.midiNotes.empty());
			QVERIFY(!ch.bassNote.isEmpty());
			for (int m : ch.midiNotes)
			{
				QVERIFY(m >= 48 && m <= 67);
			}
		}

		// Enharmonic key signatures (circle of fifths)
		QVERIFY(MusicalNotation::preferFlatsForScale(*MusicalNotation::parseScale("C minor")));
		QVERIFY(MusicalNotation::preferFlatsForScale(*MusicalNotation::parseScale("G minor")));
		QVERIFY(MusicalNotation::preferFlatsForScale(*MusicalNotation::parseScale("D minor")));
		QVERIFY(MusicalNotation::preferFlatsForScale(*MusicalNotation::parseScale("F major")));
		QVERIFY(MusicalNotation::preferFlatsForScale(*MusicalNotation::parseScale("C dorian")));
		QVERIFY(!MusicalNotation::preferFlatsForScale(*MusicalNotation::parseScale("E minor")));
		QVERIFY(!MusicalNotation::preferFlatsForScale(*MusicalNotation::parseScale("G major")));
		QVERIFY(!MusicalNotation::preferFlatsForScale(*MusicalNotation::parseScale("A minor")));
	}
};

QTEST_GUILESS_MAIN(MusicalNotationTest)
#include "MusicalNotationTest.moc"
