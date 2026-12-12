/*
 * MusicalNotation.h - Human/AI-readable musical notation, theory & SMF MIDI utilities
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

#ifndef LMMS_MUSICAL_NOTATION_H
#define LMMS_MUSICAL_NOTATION_H

#include <optional>
#include <vector>

#include <QString>
#include <QStringList>

#include "LmmsTypes.h"
#include "TimePos.h"
#include "lmms_export.h"

namespace lmms
{

struct ScaleSpec
{
	int rootPitchClass = 0; // 0 = C .. 11 = B
	QString rootName;
	QString scaleName;
	std::vector<int> intervals; // semitones from root (0..11)
};

struct ChordSpec
{
	int rootPitchClass = 0;
	QString rootName;
	QString chordName;
	std::vector<int> intervals;
	std::vector<int> midiNotes;
	QStringList noteNames;
	std::optional<int> slashBassPitchClass;
};

struct VoiceLedChord
{
	QString symbol;
	QString rootName;
	QString quality;
	std::vector<int> midiNotes;
	QStringList noteNames;
	int bassMidi = -1;
	QString bassNote;
};

struct ImportedMidiNote
{
	tick_t pos = 0;
	tick_t len = 12;
	int key = 60;
	int volume = 100;
	int trackIndex = 0;
	QString trackName;
};

struct ImportedMidiFile
{
	float bpm = 120.0f;
	int timeSigNum = 4;
	int timeSigDen = 4;
	std::vector<ImportedMidiNote> notes;
	QString error;
};

class LMMS_EXPORT MusicalNotation
{
public:
	//! Parse pitch name (e.g., "C4", "F#3", "Bb5") or raw MIDI key ("60") -> 0..127
	static std::optional<int> parseNote(const QString& expr);

	//! Format MIDI key (0..127) as standard pitch name (e.g., 60 -> "C4")
	static QString formatNote(int midiKey, bool preferFlats = false);

	//! Parse pitch class name ("C", "F#", "Bb") -> 0..11
	static std::optional<int> parsePitchClass(const QString& expr);

	//! Format pitch class (0..11) -> "C", "C#", ...
	static QString formatPitchClass(int pitchClass, bool preferFlats = false);

	//! Parse position expression: "1:1", "2:1.5", "1:2:3", "4b", "1/8", "1/8.", "1/8t", "96t", "96"
	static std::optional<tick_t> parsePosition(const QString& expr, const TimeSig& sig = TimeSig(4, 4));

	//! Parse duration expression: "4b", "1/4", "1/8.", "1/8t", "1:2", "24t", "24"
	static std::optional<tick_t> parseDuration(const QString& expr, const TimeSig& sig = TimeSig(4, 4));

	//! Format tick position to clean bar:beat notation (or "<ticks>t" if non-standard)
	static QString formatPosition(tick_t ticks, const TimeSig& sig = TimeSig(4, 4));

	//! Format tick duration to clean bar/fraction notation (or "<ticks>t" if non-standard)
	static QString formatDuration(tick_t ticks, const TimeSig& sig = TimeSig(4, 4));

	//! Parse time range token ("16.5s", "0:32.5", "16.5", or "bar:5" / "5:1" when bpm > 0) -> seconds
	static std::optional<double> parseTimeSeconds(const QString& expr, double bpm = 0.0,
		const TimeSig& sig = TimeSig(4, 4));

	//! Parse a scale/key string (e.g., "F# minor", "C dorian", "Bb major")
	static std::optional<ScaleSpec> parseScale(const QString& expr);

	//! Return all MIDI notes in the scale within [minOctave, maxOctave]
	static std::vector<int> scaleNotes(const ScaleSpec& spec, int minOctave = 3, int maxOctave = 5);

	//! Check whether a MIDI key belongs to a scale
	static bool isNoteInScale(int midiKey, const ScaleSpec& spec);

	//! Return true if the given scale/mode conventionally uses flats (e.g. C minor, F major, G minor, C dorian)
	static bool preferFlatsForScale(const ScaleSpec& spec);

	//! Parse a chord symbol (e.g., "Cmaj7", "F#m", "Dm9", "A7b9", "A7alt", "G7/B") and compute notes
	static std::optional<ChordSpec> parseChord(const QString& expr, int octave = 4, int inversion = 0);

	//! Compute a chord progression with optional smooth voice-leading within [minMidi, maxMidi]
	static std::vector<VoiceLedChord> voiceLeadProgression(const QStringList& chordSymbols,
		int minMidi = 48, int maxMidi = 67, bool voiceLead = true, QString* errorOut = nullptr);

	//! List known scale names (from LMMS ChordTable + common aliases)
	static QStringList availableScaleNames();

	//! List known chord names (from LMMS ChordTable)
	static QStringList availableChordNames();

	//! Parse a Standard MIDI File (SMF Type 0 or 1) into LMMS tick events
	static ImportedMidiFile parseMidiFile(const QString& filePath, int filterTrack = -1);

	//! Convert a string into a safe lowercase filesystem slug
	static QString slugify(const QString& text, const QString& fallback = QStringLiteral("item"));
};

} // namespace lmms

#endif // LMMS_MUSICAL_NOTATION_H
