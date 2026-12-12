/*
 * MusicalNotation.cpp - Human/AI-readable musical notation, theory & SMF MIDI utilities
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>

#include <QFile>
#include <QRegularExpression>

#include "InstrumentFunctions.h"

namespace lmms
{

namespace
{

constexpr std::array<const char*, 12> s_sharpNames = {
	"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

constexpr std::array<const char*, 12> s_flatNames = {
	"C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"
};

tick_t ticksPerBarForSig(const TimeSig& sig)
{
	const int den = sig.denominator() > 0 ? sig.denominator() : 4;
	const int num = sig.numerator() > 0 ? sig.numerator() : 4;
	return static_cast<tick_t>(std::llround(static_cast<double>(DefaultTicksPerBar) * num / den));
}

tick_t ticksPerBeatForSig(const TimeSig& sig)
{
	const int den = sig.denominator() > 0 ? sig.denominator() : 4;
	return static_cast<tick_t>(std::llround(static_cast<double>(DefaultTicksPerBar) / den));
}

std::optional<tick_t> parseFractionDuration(const QString& trimmed)
{
	static const QRegularExpression fracRe(QStringLiteral(R"(^(\d+)\s*/\s*(\d+)(\.?)(t?)$)"));
	const auto m = fracRe.match(trimmed);
	if (!m.hasMatch())
	{
		return std::nullopt;
	}
	const double num = m.captured(1).toDouble();
	const double den = m.captured(2).toDouble();
	if (den <= 0.0 || num < 0.0)
	{
		return std::nullopt;
	}
	double ticks = static_cast<double>(DefaultTicksPerBar) * (num / den);
	if (!m.captured(3).isEmpty())
	{
		ticks *= 1.5; // dotted
	}
	if (!m.captured(4).isEmpty())
	{
		ticks *= (2.0 / 3.0); // triplet
	}
	return static_cast<tick_t>(std::llround(ticks));
}

QString normalizeScaleAlias(const QString& raw)
{
	const QString s = raw.trimmed().toLower();
	if (s == QStringLiteral("maj") || s == QStringLiteral("ionian")) { return QStringLiteral("major"); }
	if (s == QStringLiteral("min") || s == QStringLiteral("m") || s == QStringLiteral("aeolian")
		|| s == QStringLiteral("natural minor"))
	{
		return QStringLiteral("minor");
	}
	if (s == QStringLiteral("pentatonic") || s == QStringLiteral("major pentatonic"))
	{
		return QStringLiteral("pentatonic major");
	}
	if (s == QStringLiteral("minor pentatonic")) { return QStringLiteral("pentatonic minor"); }
	return s;
}

uint32_t readBE32(const QByteArray& buf, int& pos)
{
	if (pos + 4 > buf.size()) { return 0; }
	const auto b0 = static_cast<uint8_t>(buf[pos]);
	const auto b1 = static_cast<uint8_t>(buf[pos + 1]);
	const auto b2 = static_cast<uint8_t>(buf[pos + 2]);
	const auto b3 = static_cast<uint8_t>(buf[pos + 3]);
	pos += 4;
	return (static_cast<uint32_t>(b0) << 24) | (static_cast<uint32_t>(b1) << 16)
		| (static_cast<uint32_t>(b2) << 8) | static_cast<uint32_t>(b3);
}

uint16_t readBE16(const QByteArray& buf, int& pos)
{
	if (pos + 2 > buf.size()) { return 0; }
	const auto b0 = static_cast<uint8_t>(buf[pos]);
	const auto b1 = static_cast<uint8_t>(buf[pos + 1]);
	pos += 2;
	return static_cast<uint16_t>((static_cast<uint16_t>(b0) << 8) | b1);
}

uint32_t readVLQ(const QByteArray& buf, int& pos, int endPos)
{
	uint32_t value = 0;
	for (int i = 0; i < 4 && pos < endPos; ++i)
	{
		const auto byte = static_cast<uint8_t>(buf[pos++]);
		value = (value << 7) | (byte & 0x7Fu);
		if ((byte & 0x80u) == 0)
		{
			break;
		}
	}
	return value;
}

} // namespace

std::optional<int> MusicalNotation::parsePitchClass(const QString& expr)
{
	const QString t = expr.trimmed();
	if (t.isEmpty()) { return std::nullopt; }

	int base = -1;
	switch (t[0].toUpper().toLatin1())
	{
	case 'C': base = 0; break;
	case 'D': base = 2; break;
	case 'E': base = 4; break;
	case 'F': base = 5; break;
	case 'G': base = 7; break;
	case 'A': base = 9; break;
	case 'B': base = 11; break;
	default: return std::nullopt;
	}

	int accidental = 0;
	for (int i = 1; i < t.size(); ++i)
	{
		const char ch = t[i].toLatin1();
		if (ch == '#' || ch == '+') { ++accidental; }
		else if (ch == 'b' || ch == '-') { --accidental; }
		else { return std::nullopt; }
	}

	int pc = (base + accidental) % 12;
	if (pc < 0) { pc += 12; }
	return pc;
}

QString MusicalNotation::formatPitchClass(int pitchClass, bool preferFlats)
{
	int pc = pitchClass % 12;
	if (pc < 0) { pc += 12; }
	return QString::fromLatin1(preferFlats ? s_flatNames[pc] : s_sharpNames[pc]);
}

std::optional<int> MusicalNotation::parseNote(const QString& expr)
{
	const QString t = expr.trimmed();
	if (t.isEmpty()) { return std::nullopt; }

	bool okInt = false;
	const int rawKey = t.toInt(&okInt);
	if (okInt)
	{
		if (rawKey >= 0 && rawKey <= 127) { return rawKey; }
		return std::nullopt;
	}

	static const QRegularExpression noteRe(QStringLiteral(R"(^([A-Ga-g])([#b]{0,2})(-?\d)$)"));
	const auto m = noteRe.match(t);
	if (!m.hasMatch())
	{
		return std::nullopt;
	}

	const auto pcOpt = parsePitchClass(m.captured(1) + m.captured(2));
	if (!pcOpt.has_value()) { return std::nullopt; }

	const int octave = m.captured(3).toInt();
	const int midi = (octave + 1) * 12 + *pcOpt;
	if (midi < 0 || midi > 127)
	{
		return std::nullopt;
	}
	return midi;
}

QString MusicalNotation::formatNote(int midiKey, bool preferFlats)
{
	const int clamped = std::clamp(midiKey, 0, 127);
	const int octave = (clamped / 12) - 1;
	const int pc = clamped % 12;
	return formatPitchClass(pc, preferFlats) + QString::number(octave);
}

std::optional<tick_t> MusicalNotation::parsePosition(const QString& expr, const TimeSig& sig)
{
	const QString t = expr.trimmed();
	if (t.isEmpty()) { return std::nullopt; }

	// Raw integer ticks
	bool okInt = false;
	const int rawTicks = t.toInt(&okInt);
	if (okInt && rawTicks >= 0) { return static_cast<tick_t>(rawTicks); }

	// Explicit ticks: "96t"
	if (t.endsWith(QLatin1Char('t'), Qt::CaseInsensitive) && !t.contains(QLatin1Char('/')))
	{
		bool ok = false;
		const int val = t.left(t.size() - 1).toInt(&ok);
		if (ok && val >= 0) { return static_cast<tick_t>(val); }
	}

	// Bar offset: "4b" or "2.5b"
	if (t.endsWith(QLatin1Char('b'), Qt::CaseInsensitive) && !t.contains(QLatin1Char(':')))
	{
		bool ok = false;
		const double bars = t.left(t.size() - 1).toDouble(&ok);
		if (ok && bars >= 0.0)
		{
			return static_cast<tick_t>(std::llround(bars * ticksPerBarForSig(sig)));
		}
	}

	// Fraction offset: "1/8", "1/4.", "1/8t"
	if (const auto frac = parseFractionDuration(t); frac.has_value())
	{
		return frac;
	}

	// bar:beat or bar:beat:sub (1-based)
	const QStringList parts = t.split(QLatin1Char(':'));
	if (parts.size() == 2 || parts.size() == 3)
	{
		bool okBar = false;
		bool okBeat = false;
		const int bar = parts[0].toInt(&okBar);
		const double beat = parts[1].toDouble(&okBeat);
		if (!okBar || !okBeat || bar < 1 || beat < 1.0)
		{
			return std::nullopt;
		}
		const tick_t barTicks = ticksPerBarForSig(sig);
		const tick_t beatTicks = ticksPerBeatForSig(sig);
		double ticks = static_cast<double>(bar - 1) * barTicks + (beat - 1.0) * beatTicks;

		if (parts.size() == 3)
		{
			bool okSub = false;
			const double sub = parts[2].toDouble(&okSub);
			if (!okSub || sub < 1.0) { return std::nullopt; }
			// Subdivisions are 16th notes relative to the beat
			ticks += (sub - 1.0) * (DefaultTicksPerBar / 16.0);
		}
		return static_cast<tick_t>(std::llround(ticks));
	}

	return std::nullopt;
}

std::optional<tick_t> MusicalNotation::parseDuration(const QString& expr, const TimeSig& sig)
{
	const QString t = expr.trimmed();
	if (t.isEmpty()) { return std::nullopt; }

	// Raw integer ticks
	bool okInt = false;
	const int rawTicks = t.toInt(&okInt);
	if (okInt && rawTicks >= 0) { return static_cast<tick_t>(rawTicks); }

	// Explicit ticks: "24t"
	if (t.endsWith(QLatin1Char('t'), Qt::CaseInsensitive) && !t.contains(QLatin1Char('/')))
	{
		bool ok = false;
		const int val = t.left(t.size() - 1).toInt(&ok);
		if (ok && val >= 0) { return static_cast<tick_t>(val); }
	}

	// Bars: "4b", "0.5b"
	if (t.endsWith(QLatin1Char('b'), Qt::CaseInsensitive) && !t.contains(QLatin1Char(':')))
	{
		bool ok = false;
		const double bars = t.left(t.size() - 1).toDouble(&ok);
		if (ok && bars >= 0.0)
		{
			return static_cast<tick_t>(std::llround(bars * ticksPerBarForSig(sig)));
		}
	}

	// Fractional note duration: "1/4", "1/8.", "1/8t"
	if (const auto frac = parseFractionDuration(t); frac.has_value())
	{
		return frac;
	}

	// "bars:beats" duration (0-based counts, e.g. "1:2" = 1 bar + 2 beats)
	const QStringList parts = t.split(QLatin1Char(':'));
	if (parts.size() == 2)
	{
		bool okBar = false;
		bool okBeat = false;
		const int bars = parts[0].toInt(&okBar);
		const double beats = parts[1].toDouble(&okBeat);
		if (okBar && okBeat && bars >= 0 && beats >= 0.0)
		{
			return static_cast<tick_t>(
				std::llround(static_cast<double>(bars) * ticksPerBarForSig(sig) + beats * ticksPerBeatForSig(sig)));
		}
	}

	return std::nullopt;
}

QString MusicalNotation::formatPosition(tick_t ticks, const TimeSig& sig)
{
	if (ticks < 0) { return QString::number(ticks) + QStringLiteral("t"); }
	const tick_t barTicks = ticksPerBarForSig(sig);
	const tick_t beatTicks = ticksPerBeatForSig(sig);
	if (barTicks <= 0 || beatTicks <= 0) { return QString::number(ticks) + QStringLiteral("t"); }

	const tick_t bar = (ticks / barTicks) + 1;
	const tick_t rem = ticks % barTicks;

	// Check exact quarter-beat resolution (1/16th notes in 4/4)
	if ((rem * 4) % beatTicks == 0)
	{
		const double beat = 1.0 + static_cast<double>(rem) / static_cast<double>(beatTicks);
		QString beatStr = QString::number(beat, 'f', 2);
		while (beatStr.endsWith(QLatin1Char('0'))) { beatStr.chop(1); }
		if (beatStr.endsWith(QLatin1Char('.'))) { beatStr.chop(1); }
		return QString::number(bar) + QLatin1Char(':') + beatStr;
	}

	return QString::number(ticks) + QStringLiteral("t");
}

QString MusicalNotation::formatDuration(tick_t ticks, const TimeSig& sig)
{
	if (ticks == 0) { return QStringLiteral("0"); }
	const tick_t barTicks = ticksPerBarForSig(sig);
	if (barTicks > 0 && ticks >= barTicks && (ticks % barTicks) == 0)
	{
		return QString::number(ticks / barTicks) + QLatin1Char('b');
	}

	struct NamedDur
	{
		tick_t ticks;
		const char* label;
	};
	static constexpr std::array<NamedDur, 16> s_standardDurations = {{
		{192, "1/1"},
		{144, "1/2."},
		{96, "1/2"},
		{72, "1/4."},
		{64, "1/2t"},
		{48, "1/4"},
		{36, "1/8."},
		{32, "1/4t"},
		{24, "1/8"},
		{18, "1/16."},
		{16, "1/8t"},
		{12, "1/16"},
		{9, "1/32."},
		{8, "1/16t"},
		{6, "1/32"},
		{3, "1/64"}
	}};

	for (const auto& entry : s_standardDurations)
	{
		if (ticks == entry.ticks)
		{
			return QString::fromLatin1(entry.label);
		}
	}

	return QString::number(ticks) + QLatin1Char('t');
}

std::optional<double> MusicalNotation::parseTimeSeconds(const QString& expr, double bpm, const TimeSig& sig)
{
	const QString t = expr.trimmed();
	if (t.isEmpty()) { return std::nullopt; }

	// Explicit bar notation: "bar:5" or "5b"
	if (t.startsWith(QStringLiteral("bar:"), Qt::CaseInsensitive) && bpm > 0.0)
	{
		bool ok = false;
		const double bar = t.mid(4).toDouble(&ok);
		if (ok && bar >= 1.0)
		{
			const double secondsPerBeat = 60.0 / bpm;
			const double beatsPerBar = static_cast<double>(sig.numerator()) * (4.0 / sig.denominator());
			return (bar - 1.0) * beatsPerBar * secondsPerBeat;
		}
		return std::nullopt;
	}

	// Seconds suffix: "16.5s" or "250ms"
	if (t.endsWith(QStringLiteral("ms"), Qt::CaseInsensitive))
	{
		bool ok = false;
		const double ms = t.left(t.size() - 2).toDouble(&ok);
		if (ok && ms >= 0.0) { return ms / 1000.0; }
		return std::nullopt;
	}
	if (t.endsWith(QLatin1Char('s'), Qt::CaseInsensitive))
	{
		bool ok = false;
		const double sec = t.left(t.size() - 1).toDouble(&ok);
		if (ok && sec >= 0.0) { return sec; }
		return std::nullopt;
	}

	// mm:ss(.frac)
	if (t.contains(QLatin1Char(':')))
	{
		const QStringList parts = t.split(QLatin1Char(':'));
		if (parts.size() == 2)
		{
			bool okMin = false;
			bool okSec = false;
			const int mins = parts[0].toInt(&okMin);
			const double secs = parts[1].toDouble(&okSec);
			if (okMin && okSec && mins >= 0 && secs >= 0.0)
			{
				return mins * 60.0 + secs;
			}
		}
		return std::nullopt;
	}

	// Plain numeric seconds
	bool ok = false;
	const double sec = t.toDouble(&ok);
	if (ok && sec >= 0.0) { return sec; }
	return std::nullopt;
}

std::optional<ScaleSpec> MusicalNotation::parseScale(const QString& expr)
{
	const QString t = expr.trimmed();
	if (t.isEmpty()) { return std::nullopt; }

	static const QRegularExpression keyRe(QStringLiteral(R"(^([A-Ga-g][#b]?)\s+(.+)$)"));
	const auto m = keyRe.match(t);
	if (!m.hasMatch())
	{
		return std::nullopt;
	}

	const QString rootStr = m.captured(1);
	const auto pcOpt = parsePitchClass(rootStr);
	if (!pcOpt.has_value()) { return std::nullopt; }

	const QString scaleQuery = normalizeScaleAlias(m.captured(2));

	// Built-in core scales (guarantees clean lookup even if ChordTable spelling differs)
	static const std::map<QString, std::vector<int>> s_commonScales = {
		{QStringLiteral("major"), {0, 2, 4, 5, 7, 9, 11}},
		{QStringLiteral("minor"), {0, 2, 3, 5, 7, 8, 10}},
		{QStringLiteral("harmonic minor"), {0, 2, 3, 5, 7, 8, 11}},
		{QStringLiteral("melodic minor"), {0, 2, 3, 5, 7, 9, 11}},
		{QStringLiteral("dorian"), {0, 2, 3, 5, 7, 9, 10}},
		{QStringLiteral("phrygian"), {0, 1, 3, 5, 7, 8, 10}},
		{QStringLiteral("lydian"), {0, 2, 4, 6, 7, 9, 11}},
		{QStringLiteral("mixolydian"), {0, 2, 4, 5, 7, 9, 10}},
		{QStringLiteral("locrian"), {0, 1, 3, 5, 6, 8, 10}},
		{QStringLiteral("pentatonic major"), {0, 2, 4, 7, 9}},
		{QStringLiteral("pentatonic minor"), {0, 3, 5, 7, 10}},
		{QStringLiteral("blues"), {0, 3, 5, 6, 7, 10}},
		{QStringLiteral("whole tone"), {0, 2, 4, 6, 8, 10}},
		{QStringLiteral("chromatic"), {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}}
	};

	const bool preferFlats = rootStr.contains(QLatin1Char('b'));
	ScaleSpec spec;
	spec.rootPitchClass = *pcOpt;
	spec.rootName = formatPitchClass(*pcOpt, preferFlats);

	if (const auto it = s_commonScales.find(scaleQuery); it != s_commonScales.end())
	{
		spec.scaleName = it->first;
		spec.intervals = it->second;
		return spec;
	}

	// Fallback to LMMS ChordTable scales
	const auto& table = InstrumentFunctionNoteStacking::ChordTable::getInstance();
	for (const auto& entry : table.chords())
	{
		if (entry.getName().trimmed().toLower() == scaleQuery)
		{
			spec.scaleName = entry.getName();
			for (int i = 0; i < entry.size(); ++i)
			{
				const int iv = entry[i] % 12;
				if (std::find(spec.intervals.begin(), spec.intervals.end(), iv) == spec.intervals.end())
				{
					spec.intervals.push_back(iv);
				}
			}
			std::sort(spec.intervals.begin(), spec.intervals.end());
			return spec;
		}
	}

	return std::nullopt;
}

std::vector<int> MusicalNotation::scaleNotes(const ScaleSpec& spec, int minOctave, int maxOctave)
{
	std::vector<int> result;
	const int low = std::clamp(minOctave, -1, 9);
	const int high = std::clamp(maxOctave, low, 9);

	for (int oct = low; oct <= high; ++oct)
	{
		for (int iv : spec.intervals)
		{
			const int midi = (oct + 1) * 12 + spec.rootPitchClass + iv;
			if (midi >= 0 && midi <= 127)
			{
				result.push_back(midi);
			}
		}
	}
	std::sort(result.begin(), result.end());
	result.erase(std::unique(result.begin(), result.end()), result.end());
	return result;
}

bool MusicalNotation::isNoteInScale(int midiKey, const ScaleSpec& spec)
{
	const int rel = ((midiKey % 12) - spec.rootPitchClass + 12) % 12;
	return std::find(spec.intervals.begin(), spec.intervals.end(), rel) != spec.intervals.end();
}

bool MusicalNotation::preferFlatsForScale(const ScaleSpec& spec)
{
	if (spec.rootName.contains(QLatin1Char('b'))) { return true; }
	if (spec.rootName.contains(QLatin1Char('#'))) { return false; }

	const QString mode = spec.scaleName.trimmed().toLower();
	int majorOffset = 0; // semitones from mode tonic up to relative major tonic
	if (mode == QStringLiteral("minor") || mode == QStringLiteral("aeolian")
		|| mode == QStringLiteral("natural_minor") || mode == QStringLiteral("harmonic_minor")
		|| mode == QStringLiteral("melodic_minor") || mode == QStringLiteral("pentatonic_minor")
		|| mode == QStringLiteral("blues"))
	{
		majorOffset = 3;
	}
	else if (mode == QStringLiteral("dorian")) { majorOffset = 10; }
	else if (mode == QStringLiteral("phrygian")) { majorOffset = 8; }
	else if (mode == QStringLiteral("lydian")) { majorOffset = 7; }
	else if (mode == QStringLiteral("mixolydian")) { majorOffset = 5; }
	else if (mode == QStringLiteral("locrian")) { majorOffset = 1; }

	const int relMajPc = (spec.rootPitchClass + majorOffset) % 12;
	// Flat major key signatures on the circle of fifths: F(5), Bb(10), Eb(3), Ab(8), Db(1), Gb(6)
	return relMajPc == 5 || relMajPc == 10 || relMajPc == 3
		|| relMajPc == 8 || relMajPc == 1 || relMajPc == 6;
}

namespace
{

int letterIndexForPitchName(const QString& name)
{
	if (name.isEmpty()) { return 0; }
	switch (name[0].toUpper().toLatin1())
	{
	case 'C': return 0;
	case 'D': return 1;
	case 'E': return 2;
	case 'F': return 3;
	case 'G': return 4;
	case 'A': return 5;
	case 'B': return 6;
	default: return 0;
	}
}

QString spellPitchClassForDegree(int rootLetter, int pc, int degreeOffset, bool preferFlats)
{
	static constexpr std::array<int, 7> s_letterPc = {0, 2, 4, 5, 7, 9, 11};
	static constexpr std::array<const char*, 7> s_letterNames = {"C", "D", "E", "F", "G", "A", "B"};

	const int targetLetter = (rootLetter + degreeOffset) % 7;
	int diff = (pc - s_letterPc[targetLetter] + 12) % 12;
	if (diff > 6) { diff -= 12; }

	// Prefer clean single accidental (#/b/natural) matching the intended letter name
	if (diff == 0) { return QString::fromLatin1(s_letterNames[targetLetter]); }
	if (diff == 1)
	{
		// Avoid E# / B# unless explicitly sharp-heavy; prefer F / C for crisp notation
		if (targetLetter == 2 || targetLetter == 6) { return MusicalNotation::formatPitchClass(pc, preferFlats); }
		return QString::fromLatin1(s_letterNames[targetLetter]) + QLatin1Char('#');
	}
	if (diff == -1)
	{
		// Avoid Cb / Fb; prefer B / E for crisp notation
		if (targetLetter == 0 || targetLetter == 3) { return MusicalNotation::formatPitchClass(pc, preferFlats); }
		return QString::fromLatin1(s_letterNames[targetLetter]) + QLatin1Char('b');
	}
	return MusicalNotation::formatPitchClass(pc, preferFlats);
}

QString formatSpelledNote(int midiKey, const QString& pitchClassName)
{
	const int clamped = std::clamp(midiKey, 0, 127);
	const int octave = (clamped / 12) - 1;
	return pitchClassName + QString::number(octave);
}

struct ChordTone
{
	int interval = 0;      // semitones above root
	int degreeOffset = 0;  // diatonic letter offset (0..6): 0=1, 1=2/9, 2=3, 3=4/11, 4=5, 5=6/13, 6=7
	bool preferFlat = false;
};

int defaultDegreeForInterval(int iv)
{
	const int mod = ((iv % 12) + 12) % 12;
	switch (mod)
	{
	case 0: return 0; // root
	case 1: return 1; // b9 / b2
	case 2: return 1; // 9 / 2
	case 3: return 2; // b3
	case 4: return 2; // 3
	case 5: return 3; // 11 / 4
	case 6: return (iv >= 12) ? 3 : 4; // #11 vs b5
	case 7: return 4; // 5
	case 8: return (iv >= 12) ? 5 : 4; // b13 vs #5
	case 9: return 5; // 13 / 6
	case 10: return 6; // b7
	case 11: return 6; // 7
	default: return 0;
	}
}

bool defaultPreferFlatForInterval(int iv, bool rootHasFlat)
{
	const int mod = ((iv % 12) + 12) % 12;
	if (mod == 1 || mod == 3 || mod == 10) { return true; }
	if (mod == 6 && iv < 12) { return true; } // b5
	if (mod == 8 && iv >= 12) { return true; } // b13
	if (mod == 6 && iv >= 12) { return false; } // #11
	if (mod == 8 && iv < 12) { return false; } // #5
	return rootHasFlat;
}

std::optional<std::vector<ChordTone>> parseChordTones(const QString& rawQuality, bool rootHasFlat)
{
	const QString q = rawQuality.trimmed();
	const QString ql = q.toLower();

	auto makeTones = [&](std::initializer_list<std::tuple<int, int, bool>> list)
	{
		std::vector<ChordTone> out;
		for (const auto& [iv, deg, flat] : list)
		{
			out.push_back(ChordTone{iv, deg, flat});
		}
		return out;
	};

	// Fast lookup for common complete symbols (including jazz extensions & alterations)
	static const std::map<QString, std::vector<ChordTone>> s_exact = {
		{QStringLiteral(""), makeTones({{0,0,false},{4,2,false},{7,4,false}})},
		{QStringLiteral("maj"), makeTones({{0,0,false},{4,2,false},{7,4,false}})},
		{QStringLiteral("major"), makeTones({{0,0,false},{4,2,false},{7,4,false}})},
		{QStringLiteral("m"), makeTones({{0,0,false},{3,2,true},{7,4,false}})},
		{QStringLiteral("min"), makeTones({{0,0,false},{3,2,true},{7,4,false}})},
		{QStringLiteral("minor"), makeTones({{0,0,false},{3,2,true},{7,4,false}})},
		{QStringLiteral("-"), makeTones({{0,0,false},{3,2,true},{7,4,false}})},
		{QStringLiteral("dim"), makeTones({{0,0,false},{3,2,true},{6,4,true}})},
		{QStringLiteral("o"), makeTones({{0,0,false},{3,2,true},{6,4,true}})},
		{QStringLiteral("aug"), makeTones({{0,0,false},{4,2,false},{8,4,false}})},
		{QStringLiteral("+"), makeTones({{0,0,false},{4,2,false},{8,4,false}})},
		{QStringLiteral("sus2"), makeTones({{0,0,false},{2,1,false},{7,4,false}})},
		{QStringLiteral("sus4"), makeTones({{0,0,false},{5,3,false},{7,4,false}})},
		{QStringLiteral("sus"), makeTones({{0,0,false},{5,3,false},{7,4,false}})},
		{QStringLiteral("5"), makeTones({{0,0,false},{7,4,false}})},
		{QStringLiteral("6"), makeTones({{0,0,false},{4,2,false},{7,4,false},{9,5,false}})},
		{QStringLiteral("m6"), makeTones({{0,0,false},{3,2,true},{7,4,false},{9,5,false}})},
		{QStringLiteral("6/9"), makeTones({{0,0,false},{4,2,false},{7,4,false},{9,5,false},{14,1,false}})},
		{QStringLiteral("69"), makeTones({{0,0,false},{4,2,false},{7,4,false},{9,5,false},{14,1,false}})},
		{QStringLiteral("m6/9"), makeTones({{0,0,false},{3,2,true},{7,4,false},{9,5,false},{14,1,false}})},
		{QStringLiteral("7"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true}})},
		{QStringLiteral("maj7"), makeTones({{0,0,false},{4,2,false},{7,4,false},{11,6,false}})},
		{QStringLiteral("m7"), makeTones({{0,0,false},{3,2,true},{7,4,false},{10,6,true}})},
		{QStringLiteral("min7"), makeTones({{0,0,false},{3,2,true},{7,4,false},{10,6,true}})},
		{QStringLiteral("-7"), makeTones({{0,0,false},{3,2,true},{7,4,false},{10,6,true}})},
		{QStringLiteral("mmaj7"), makeTones({{0,0,false},{3,2,true},{7,4,false},{11,6,false}})},
		{QStringLiteral("m(maj7)"), makeTones({{0,0,false},{3,2,true},{7,4,false},{11,6,false}})},
		{QStringLiteral("dim7"), makeTones({{0,0,false},{3,2,true},{6,4,true},{9,5,true}})},
		{QStringLiteral("o7"), makeTones({{0,0,false},{3,2,true},{6,4,true},{9,5,true}})},
		{QStringLiteral("m7b5"), makeTones({{0,0,false},{3,2,true},{6,4,true},{10,6,true}})},
		{QStringLiteral("min7b5"), makeTones({{0,0,false},{3,2,true},{6,4,true},{10,6,true}})},
		{QStringLiteral("halfdim"), makeTones({{0,0,false},{3,2,true},{6,4,true},{10,6,true}})},
		{QStringLiteral("7sus4"), makeTones({{0,0,false},{5,3,false},{7,4,false},{10,6,true}})},
		{QStringLiteral("9sus4"), makeTones({{0,0,false},{5,3,false},{7,4,false},{10,6,true},{14,1,false}})},
		{QStringLiteral("13sus4"), makeTones({{0,0,false},{5,3,false},{7,4,false},{10,6,true},{14,1,false},{21,5,false}})},
		{QStringLiteral("7alt"), makeTones({{0,0,false},{4,2,false},{10,6,true},{13,1,true},{20,5,true}})},
		{QStringLiteral("alt"), makeTones({{0,0,false},{4,2,false},{10,6,true},{13,1,true},{20,5,true}})},
		{QStringLiteral("7b9"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true},{13,1,true}})},
		{QStringLiteral("7#9"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true},{15,1,false}})},
		{QStringLiteral("7#11"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true},{18,3,false}})},
		{QStringLiteral("7b13"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true},{20,5,true}})},
		{QStringLiteral("7b5"), makeTones({{0,0,false},{4,2,false},{6,4,true},{10,6,true}})},
		{QStringLiteral("7#5"), makeTones({{0,0,false},{4,2,false},{8,4,false},{10,6,true}})},
		{QStringLiteral("7b9b13"), makeTones({{0,0,false},{4,2,false},{10,6,true},{13,1,true},{20,5,true}})},
		{QStringLiteral("7#9b13"), makeTones({{0,0,false},{4,2,false},{10,6,true},{15,1,false},{20,5,true}})},
		{QStringLiteral("maj7#11"), makeTones({{0,0,false},{4,2,false},{7,4,false},{11,6,false},{18,3,false}})},
		{QStringLiteral("maj7#5"), makeTones({{0,0,false},{4,2,false},{8,4,false},{11,6,false}})},
		{QStringLiteral("maj9#11"), makeTones({{0,0,false},{4,2,false},{7,4,false},{11,6,false},{14,1,false},{18,3,false}})},
		{QStringLiteral("add9"), makeTones({{0,0,false},{4,2,false},{7,4,false},{14,1,false}})},
		{QStringLiteral("madd9"), makeTones({{0,0,false},{3,2,true},{7,4,false},{14,1,false}})},
		{QStringLiteral("add11"), makeTones({{0,0,false},{4,2,false},{7,4,false},{17,3,false}})},
		{QStringLiteral("9"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true},{14,1,false}})},
		{QStringLiteral("maj9"), makeTones({{0,0,false},{4,2,false},{7,4,false},{11,6,false},{14,1,false}})},
		{QStringLiteral("m9"), makeTones({{0,0,false},{3,2,true},{7,4,false},{10,6,true},{14,1,false}})},
		{QStringLiteral("min9"), makeTones({{0,0,false},{3,2,true},{7,4,false},{10,6,true},{14,1,false}})},
		{QStringLiteral("9#11"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true},{14,1,false},{18,3,false}})},
		{QStringLiteral("9b5"), makeTones({{0,0,false},{4,2,false},{6,4,true},{10,6,true},{14,1,false}})},
		{QStringLiteral("9#5"), makeTones({{0,0,false},{4,2,false},{8,4,false},{10,6,true},{14,1,false}})},
		{QStringLiteral("11"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true},{14,1,false},{17,3,false}})},
		{QStringLiteral("m11"), makeTones({{0,0,false},{3,2,true},{7,4,false},{10,6,true},{14,1,false},{17,3,false}})},
		{QStringLiteral("maj11"), makeTones({{0,0,false},{4,2,false},{7,4,false},{11,6,false},{14,1,false},{17,3,false}})},
		{QStringLiteral("13"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true},{14,1,false},{21,5,false}})},
		{QStringLiteral("m13"), makeTones({{0,0,false},{3,2,true},{7,4,false},{10,6,true},{14,1,false},{21,5,false}})},
		{QStringLiteral("maj13"), makeTones({{0,0,false},{4,2,false},{7,4,false},{11,6,false},{14,1,false},{21,5,false}})},
		{QStringLiteral("13b9"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true},{13,1,true},{21,5,false}})},
		{QStringLiteral("13#11"), makeTones({{0,0,false},{4,2,false},{7,4,false},{10,6,true},{14,1,false},{18,3,false},{21,5,false}})}
	};

	if (const auto it = s_exact.find(ql); it != s_exact.end())
	{
		return it->second;
	}

	// Compositional jazz modifier parser for combinations like "m9b5", "7(b9,#11)", "maj9#5", etc.
	QString rem = ql;
	rem.remove(QLatin1Char('('));
	rem.remove(QLatin1Char(')'));
	rem.remove(QLatin1Char(','));
	rem.remove(QLatin1Char(' '));

	std::vector<ChordTone> tones;
	tones.push_back({0, 0, rootHasFlat});

	bool isMinor = false;
	bool isDim = false;
	bool isAug = false;
	bool isMaj7 = false;
	if (rem.startsWith(QStringLiteral("maj")))
	{
		isMaj7 = true;
		rem = rem.mid(3);
	}
	else if (rem.startsWith(QStringLiteral("min")))
	{
		isMinor = true;
		rem = rem.mid(3);
	}
	else if (rem.startsWith(QStringLiteral("dim")))
	{
		isDim = true;
		rem = rem.mid(3);
	}
	else if (rem.startsWith(QStringLiteral("aug")))
	{
		isAug = true;
		rem = rem.mid(3);
	}
	else if (rem.startsWith(QLatin1Char('m')) && !rem.startsWith(QStringLiteral("maj")))
	{
		isMinor = true;
		rem = rem.mid(1);
	}

	// Triad third & fifth
	tones.push_back({(isMinor || isDim) ? 3 : 4, 2, (isMinor || isDim) || rootHasFlat});
	tones.push_back({isDim ? 6 : (isAug ? 8 : 7), 4, isDim || rootHasFlat});

	auto replaceOrAddDegree = [&](int deg, int iv, bool flat)
	{
		for (auto& t : tones)
		{
			if (t.degreeOffset == deg)
			{
				t.interval = iv;
				t.preferFlat = flat;
				return;
			}
		}
		tones.push_back({iv, deg, flat});
	};

	// Base extension number (7, 9, 11, 13, 6)
	bool consumedAny = isMinor || isDim || isAug || isMaj7;
	if (rem.startsWith(QStringLiteral("13")))
	{
		tones.push_back({isMaj7 ? 11 : 10, 6, !isMaj7});
		tones.push_back({14, 1, rootHasFlat});
		tones.push_back({21, 5, rootHasFlat});
		rem = rem.mid(2);
		consumedAny = true;
	}
	else if (rem.startsWith(QStringLiteral("11")))
	{
		tones.push_back({isMaj7 ? 11 : 10, 6, !isMaj7});
		tones.push_back({14, 1, rootHasFlat});
		tones.push_back({17, 3, rootHasFlat});
		rem = rem.mid(2);
		consumedAny = true;
	}
	else if (rem.startsWith(QStringLiteral("9")))
	{
		tones.push_back({isMaj7 ? 11 : 10, 6, !isMaj7});
		tones.push_back({14, 1, rootHasFlat});
		rem = rem.mid(1);
		consumedAny = true;
	}
	else if (rem.startsWith(QStringLiteral("7")))
	{
		tones.push_back({isDim ? 9 : (isMaj7 ? 11 : 10), isDim ? 5 : 6, !isMaj7});
		rem = rem.mid(1);
		consumedAny = true;
	}
	else if (rem.startsWith(QStringLiteral("6")))
	{
		tones.push_back({9, 5, rootHasFlat});
		rem = rem.mid(1);
		consumedAny = true;
	}

	// Parse alterations: b5, #5, b9, #9, #11, b13, add9, add11, add13, sus4, sus2, alt, no5
	while (!rem.isEmpty())
	{
		if (rem.startsWith(QStringLiteral("b5"))) { replaceOrAddDegree(4, 6, true); rem = rem.mid(2); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("#5"))) { replaceOrAddDegree(4, 8, false); rem = rem.mid(2); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("b9"))) { replaceOrAddDegree(1, 13, true); rem = rem.mid(2); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("#9"))) { replaceOrAddDegree(1, 15, false); rem = rem.mid(2); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("#11"))) { replaceOrAddDegree(3, 18, false); rem = rem.mid(3); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("b13"))) { replaceOrAddDegree(5, 20, true); rem = rem.mid(3); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("add9"))) { replaceOrAddDegree(1, 14, rootHasFlat); rem = rem.mid(4); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("add11"))) { replaceOrAddDegree(3, 17, rootHasFlat); rem = rem.mid(5); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("add13"))) { replaceOrAddDegree(5, 21, rootHasFlat); rem = rem.mid(5); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("sus4"))) { replaceOrAddDegree(2, 5, rootHasFlat); rem = rem.mid(4); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("sus2"))) { replaceOrAddDegree(2, 2, rootHasFlat); rem = rem.mid(4); consumedAny = true; }
		else if (rem.startsWith(QStringLiteral("no5")))
		{
			tones.erase(std::remove_if(tones.begin(), tones.end(), [](const ChordTone& t) { return t.degreeOffset == 4; }),
				tones.end());
			rem = rem.mid(3);
			consumedAny = true;
		}
		else if (rem.startsWith(QStringLiteral("alt")))
		{
			tones.erase(std::remove_if(tones.begin(), tones.end(), [](const ChordTone& t) { return t.degreeOffset == 4; }),
				tones.end());
			replaceOrAddDegree(1, 13, true);
			replaceOrAddDegree(5, 20, true);
			rem = rem.mid(3);
			consumedAny = true;
		}
		else
		{
			return std::nullopt;
		}
	}

	if (consumedAny)
	{
		std::sort(tones.begin(), tones.end(),
			[](const ChordTone& a, const ChordTone& b) { return a.interval < b.interval; });
		return tones;
	}
	return std::nullopt;
}

} // namespace

std::optional<ChordSpec> MusicalNotation::parseChord(const QString& expr, int octave, int inversion)
{
	QString t = expr.trimmed();
	if (t.isEmpty()) { return std::nullopt; }

	// Handle slash bass note (e.g., "C/E", "Dm7/G"), without breaking "6/9" chords
	std::optional<int> slashBassPc;
	QString slashBassStr;
	const int slashIdx = t.lastIndexOf(QLatin1Char('/'));
	if (slashIdx > 0)
	{
		const QString candidateBass = t.mid(slashIdx + 1).trimmed();
		if (const auto parsedBass = parsePitchClass(candidateBass); parsedBass.has_value())
		{
			slashBassPc = parsedBass;
			slashBassStr = candidateBass;
			t = t.left(slashIdx).trimmed();
		}
	}

	static const QRegularExpression chordRe(QStringLiteral(R"(^([A-Ga-g][#b]?)(.*)$)"));
	const auto m = chordRe.match(t);
	if (!m.hasMatch()) { return std::nullopt; }

	const QString rootStr = m.captured(1);
	const auto rootPc = parsePitchClass(rootStr);
	if (!rootPc.has_value()) { return std::nullopt; }

	const QString quality = m.captured(2).trimmed();
	const QString qLower = quality.toLower();
	const bool rootHasFlat = rootStr.contains(QLatin1Char('b')) || rootStr.toUpper() == QStringLiteral("F");

	std::vector<ChordTone> tones;
	if (const auto parsedTones = parseChordTones(quality, rootHasFlat); parsedTones.has_value())
	{
		tones = *parsedTones;
	}
	else
	{
		// Fallback to LMMS ChordTable
		const auto& table = InstrumentFunctionNoteStacking::ChordTable::getInstance();
		for (const auto& entry : table.chords())
		{
			if (entry.getName().trimmed().toLower() == qLower)
			{
				for (int i = 0; i < entry.size(); ++i)
				{
					const int iv = entry[i];
					tones.push_back({iv, defaultDegreeForInterval(iv), defaultPreferFlatForInterval(iv, rootHasFlat)});
				}
				break;
			}
		}
	}

	if (tones.empty()) { return std::nullopt; }

	const int rootLetter = letterIndexForPitchName(rootStr);
	const bool rootPreferFlats = rootStr.contains(QLatin1Char('b'));
	ChordSpec spec;
	spec.rootPitchClass = *rootPc;
	spec.rootName = formatPitchClass(*rootPc, rootPreferFlats);
	spec.chordName = quality.isEmpty() ? QStringLiteral("major") : quality;
	spec.slashBassPitchClass = slashBassPc;

	const int baseMidi = (octave + 1) * 12 + *rootPc;
	std::vector<std::pair<int, QString>> voiced;
	for (const auto& tone : tones)
	{
		spec.intervals.push_back(tone.interval);
		const int midi = std::clamp(baseMidi + tone.interval, 0, 127);
		const QString pcName = (tone.interval == 0)
			? spec.rootName
			: spellPitchClassForDegree(rootLetter, (*rootPc + tone.interval) % 12, tone.degreeOffset,
				tone.preferFlat || rootPreferFlats);
		voiced.push_back({midi, pcName});
	}

	const int invCount = std::max(0, inversion);
	for (int i = 0; i < invCount && !voiced.empty(); ++i)
	{
		auto lowest = voiced.front();
		lowest.first = std::clamp(lowest.first + 12, 0, 127);
		voiced.erase(voiced.begin());
		voiced.push_back(lowest);
	}

	if (slashBassPc.has_value())
	{
		int bassMidi = octave * 12 + *slashBassPc;
		while (!voiced.empty() && bassMidi >= voiced.front().first)
		{
			bassMidi -= 12;
		}
		if (bassMidi >= 0)
		{
			const QString bassPcName = formatPitchClass(*slashBassPc, slashBassStr.contains(QLatin1Char('b')));
			voiced.insert(voiced.begin(), {bassMidi, bassPcName});
		}
	}

	for (const auto& [midi, pcName] : voiced)
	{
		spec.midiNotes.push_back(midi);
		spec.noteNames.append(formatSpelledNote(midi, pcName));
	}

	return spec;
}

std::vector<VoiceLedChord> MusicalNotation::voiceLeadProgression(const QStringList& chordSymbols,
	int minMidi, int maxMidi, bool voiceLead, QString* errorOut)
{
	std::vector<VoiceLedChord> result;
	if (chordSymbols.isEmpty())
	{
		if (errorOut) { *errorOut = QStringLiteral("Empty chord progression"); }
		return result;
	}

	const int low = std::clamp(minMidi, 24, 96);
	const int high = std::clamp(std::max(maxMidi, low + 12), low + 12, 108);
	const double rangeCenter = 0.5 * (low + high);

	std::vector<int> prevNotes;

	for (const QString& rawSym : chordSymbols)
	{
		const QString sym = rawSym.trimmed();
		if (sym.isEmpty()) { continue; }

		const auto spec = parseChord(sym, 4, 0);
		if (!spec.has_value())
		{
			if (errorOut) { *errorOut = QStringLiteral("Unrecognized chord in progression: '%1'").arg(sym); }
			return {};
		}

		// Build pitch-class -> spelled name table from parsed chord
		std::map<int, QString> pcToName;
		std::vector<int> uniquePcs;
		for (std::size_t i = 0; i < spec->midiNotes.size(); ++i)
		{
			const int pc = spec->midiNotes[i] % 12;
			if (pcToName.find(pc) == pcToName.end())
			{
				QString name = i < static_cast<std::size_t>(spec->noteNames.size())
					? spec->noteNames[static_cast<int>(i)]
					: formatNote(spec->midiNotes[i]);
				// Strip octave digits from name to get pitch class spelling
				while (!name.isEmpty() && (name.back().isDigit() || name.back() == QLatin1Char('-')))
				{
					name.chop(1);
				}
				pcToName[pc] = name;
				uniquePcs.push_back(pc);
			}
		}

		// Compute bass note cleanly below/at the low end of range
		const int bassPc = spec->slashBassPitchClass.value_or(spec->rootPitchClass);
		int bassMidi = low - 12;
		while (bassMidi % 12 != bassPc) { ++bassMidi; }
		if (bassMidi < 36) { bassMidi += 12; }
		if (bassMidi > low) { bassMidi -= 12; }
		bassMidi = std::clamp(bassMidi, 28, 60);
		const QString bassPcName = pcToName.count(bassPc) ? pcToName[bassPc] : formatPitchClass(bassPc);

		// Generate candidate close/drop voicings of uniquePcs inside [low, high]
		std::vector<std::vector<int>> candidates;
		const std::size_t k = uniquePcs.size();

		if (!voiceLead)
		{
			// Root position fitted into [low, high]
			std::vector<int> v;
			int cur = low;
			while (cur % 12 != uniquePcs[0]) { ++cur; }
			for (int pc : uniquePcs)
			{
				int n = cur;
				while (n % 12 != pc) { ++n; }
				while (n > high && n - 12 >= low) { n -= 12; }
				v.push_back(n);
				cur = n + 1;
			}
			std::sort(v.begin(), v.end());
			candidates.push_back(std::move(v));
		}
		else
		{
			// For each rotation of chord tones, construct close voicings starting at every valid octave in [low, high]
			for (std::size_t rot = 0; rot < k; ++rot)
			{
				const int bottomPc = uniquePcs[rot];
				for (int start = low; start <= high; ++start)
				{
					if (start % 12 != bottomPc) { continue; }
					std::vector<int> v;
					v.push_back(start);
					int cur = start;
					bool valid = true;
					for (std::size_t step = 1; step < k; ++step)
					{
						const int pc = uniquePcs[(rot + step) % k];
						int next = cur + 1;
						while (next % 12 != pc) { ++next; }
						if (next > high)
						{
							valid = false;
							break;
						}
						v.push_back(next);
						cur = next;
					}
					if (valid)
					{
						candidates.push_back(std::move(v));
					}
				}
			}

			// Fallback if chord span exceeds [low, high]: fold every pitch class closest to rangeCenter
			if (candidates.empty())
			{
				std::vector<int> v;
				for (int pc : uniquePcs)
				{
					int best = low;
					double bestDist = 1e9;
					for (int m = low; m <= high; ++m)
					{
						if (m % 12 == pc)
						{
							const double d = std::fabs(m - rangeCenter);
							if (d < bestDist) { bestDist = d; best = m; }
						}
					}
					v.push_back(best);
				}
				std::sort(v.begin(), v.end());
				v.erase(std::unique(v.begin(), v.end()), v.end());
				candidates.push_back(std::move(v));
			}
		}

		// Score candidates
		std::vector<int> bestVoicing = candidates.front();
		double bestCost = 1e18;
		for (const auto& cand : candidates)
		{
			double cost = 0.0;
			double mean = 0.0;
			for (int n : cand) { mean += n; }
			mean /= std::max<std::size_t>(1, cand.size());

			if (prevNotes.empty())
			{
				// First chord: center comfortably in [low, high] and keep compact spread
				cost = std::fabs(mean - rangeCenter) * 2.0 + (cand.back() - cand.front()) * 0.25;
			}
			else
			{
				// Voice-leading distance: match each voice in cand to nearest voice in prevNotes + vice versa
				double moveSum = 0.0;
				int commonTones = 0;
				for (int n : cand)
				{
					int minD = 999;
					for (int p : prevNotes) { minD = std::min(minD, std::abs(n - p)); }
					moveSum += minD;
					if (minD == 0) { ++commonTones; }
					if (minD > 4) { moveSum += (minD - 4) * 0.7; }
				}
				for (int p : prevNotes)
				{
					int minD = 999;
					for (int n : cand) { minD = std::min(minD, std::abs(n - p)); }
					moveSum += minD * 0.6;
				}
				// Slight centering pull so voices don't drift out of range over long progressions
				cost = moveSum - commonTones * 0.8 + std::fabs(mean - rangeCenter) * 0.35;
			}

			if (cost < bestCost)
			{
				bestCost = cost;
				bestVoicing = cand;
			}
		}

		VoiceLedChord out;
		out.symbol = sym;
		out.rootName = spec->rootName;
		out.quality = spec->chordName;
		out.midiNotes = bestVoicing;
		out.bassMidi = bassMidi;
		out.bassNote = formatSpelledNote(bassMidi, bassPcName);
		for (int m : bestVoicing)
		{
			const int pc = m % 12;
			out.noteNames.append(formatSpelledNote(m, pcToName.count(pc) ? pcToName[pc] : formatPitchClass(pc)));
		}

		prevNotes = bestVoicing;
		result.push_back(std::move(out));
	}

	return result;
}

QStringList MusicalNotation::availableScaleNames()
{
	QStringList names = {
		QStringLiteral("major"), QStringLiteral("minor"), QStringLiteral("harmonic minor"),
		QStringLiteral("melodic minor"), QStringLiteral("dorian"), QStringLiteral("phrygian"),
		QStringLiteral("lydian"), QStringLiteral("mixolydian"), QStringLiteral("locrian"),
		QStringLiteral("pentatonic major"), QStringLiteral("pentatonic minor"),
		QStringLiteral("blues"), QStringLiteral("whole tone"), QStringLiteral("chromatic")
	};
	const auto& table = InstrumentFunctionNoteStacking::ChordTable::getInstance();
	for (const auto& entry : table.chords())
	{
		if (entry.isScale() && !names.contains(entry.getName(), Qt::CaseInsensitive))
		{
			names.append(entry.getName());
		}
	}
	return names;
}

QStringList MusicalNotation::availableChordNames()
{
	QStringList names = {
		QStringLiteral("maj"), QStringLiteral("m"), QStringLiteral("dim"), QStringLiteral("aug"),
		QStringLiteral("sus2"), QStringLiteral("sus4"), QStringLiteral("5"), QStringLiteral("6"),
		QStringLiteral("m6"), QStringLiteral("7"), QStringLiteral("maj7"), QStringLiteral("m7"),
		QStringLiteral("mmaj7"), QStringLiteral("dim7"), QStringLiteral("m7b5"),
		QStringLiteral("add9"), QStringLiteral("9"), QStringLiteral("maj9"), QStringLiteral("m9"),
		QStringLiteral("11"), QStringLiteral("13")
	};
	return names;
}

ImportedMidiFile MusicalNotation::parseMidiFile(const QString& filePath, int filterTrack)
{
	ImportedMidiFile result;
	QFile f(filePath);
	if (!f.open(QIODevice::ReadOnly))
	{
		result.error = QStringLiteral("Could not open MIDI file: ") + filePath;
		return result;
	}

	const QByteArray data = f.readAll();
	int pos = 0;
	if (data.size() < 14 || data.mid(0, 4) != "MThd")
	{
		result.error = QStringLiteral("Invalid Standard MIDI File header (missing MThd)");
		return result;
	}
	pos = 4;
	const uint32_t headerLen = readBE32(data, pos);
	if (headerLen < 6 || pos + static_cast<int>(headerLen) > data.size())
	{
		result.error = QStringLiteral("Truncated MIDI header chunk");
		return result;
	}
	/*uint16_t format =*/ readBE16(data, pos);
	const uint16_t numTracks = readBE16(data, pos);
	const uint16_t division = readBE16(data, pos);
	pos = 8 + static_cast<int>(headerLen);

	if ((division & 0x8000u) != 0 || division == 0)
	{
		result.error = QStringLiteral("SMPTE timecode MIDI division is not supported");
		return result;
	}
	const double ticksScale = static_cast<double>(DefaultTicksPerBar / 4.0) / static_cast<double>(division);

	for (int trackIdx = 0; trackIdx < numTracks && pos + 8 <= data.size(); ++trackIdx)
	{
		if (data.mid(pos, 4) != "MTrk")
		{
			// Skip unknown chunk
			pos += 4;
			const uint32_t chunkLen = readBE32(data, pos);
			pos += static_cast<int>(chunkLen);
			continue;
		}
		pos += 4;
		const uint32_t trackLen = readBE32(data, pos);
		const int trackEnd = std::min(pos + static_cast<int>(trackLen), static_cast<int>(data.size()));

		uint64_t absMidiTick = 0;
		uint8_t runningStatus = 0;
		QString trackName;

		struct ActiveNote
		{
			uint64_t startTick = 0;
			int velocity = 100;
		};
		std::map<std::pair<int, int>, std::vector<ActiveNote>> active; // (channel, key) -> stack

		while (pos < trackEnd)
		{
			const uint32_t delta = readVLQ(data, pos, trackEnd);
			absMidiTick += delta;
			if (pos >= trackEnd) { break; }

			auto status = static_cast<uint8_t>(data[pos]);
			if (status >= 0x80u)
			{
				++pos;
				if (status < 0xF0u) { runningStatus = status; }
			}
			else
			{
				status = runningStatus;
			}

			if (status == 0xFFu) // Meta event
			{
				if (pos >= trackEnd) { break; }
				const auto metaType = static_cast<uint8_t>(data[pos++]);
				const uint32_t metaLen = readVLQ(data, pos, trackEnd);
				const int metaEnd = std::min(pos + static_cast<int>(metaLen), trackEnd);

				if (metaType == 0x03u && metaLen > 0) // Track name
				{
					trackName = QString::fromUtf8(data.mid(pos, metaEnd - pos)).trimmed();
				}
				else if (metaType == 0x51u && metaEnd - pos >= 3) // Tempo (us per quarter note)
				{
					const uint32_t usPerBeat = (static_cast<uint32_t>(static_cast<uint8_t>(data[pos])) << 16)
						| (static_cast<uint32_t>(static_cast<uint8_t>(data[pos + 1])) << 8)
						| static_cast<uint32_t>(static_cast<uint8_t>(data[pos + 2]));
					if (usPerBeat > 0) { result.bpm = 60000000.0f / static_cast<float>(usPerBeat); }
				}
				else if (metaType == 0x58u && metaEnd - pos >= 2) // Time signature
				{
					result.timeSigNum = static_cast<uint8_t>(data[pos]);
					result.timeSigDen = 1 << static_cast<uint8_t>(data[pos + 1]);
				}
				pos = metaEnd;
			}
			else if (status == 0xF0u || status == 0xF7u) // SysEx
			{
				const uint32_t len = readVLQ(data, pos, trackEnd);
				pos = std::min(pos + static_cast<int>(len), trackEnd);
			}
			else
			{
				const uint8_t eventType = status & 0xF0u;
				const int channel = status & 0x0Fu;

				if (eventType == 0xC0u || eventType == 0xD0u)
				{
					pos = std::min(pos + 1, trackEnd);
				}
				else if (pos + 2 <= trackEnd)
				{
					const auto d1 = static_cast<uint8_t>(data[pos++]);
					const auto d2 = static_cast<uint8_t>(data[pos++]);

					if (eventType == 0x90u && d2 > 0)
					{
						const int vol = std::clamp(static_cast<int>(std::lround(d2 * 100.0 / 127.0)), 1, 200);
						active[{channel, static_cast<int>(d1)}].push_back({absMidiTick, vol});
					}
					else if (eventType == 0x80u || (eventType == 0x90u && d2 == 0))
					{
						auto it = active.find({channel, static_cast<int>(d1)});
						if (it != active.end() && !it->second.empty())
						{
							const auto start = it->second.front();
							it->second.erase(it->second.begin());

							if (filterTrack < 0 || filterTrack == trackIdx)
							{
								ImportedMidiNote note;
								note.pos = static_cast<tick_t>(std::llround(start.startTick * ticksScale));
								const uint64_t durMidi = absMidiTick > start.startTick
									? (absMidiTick - start.startTick) : 1;
								note.len = std::max<tick_t>(
									1, static_cast<tick_t>(std::llround(durMidi * ticksScale)));
								note.key = static_cast<int>(d1);
								note.volume = start.velocity;
								note.trackIndex = trackIdx;
								note.trackName = trackName;
								result.notes.push_back(note);
							}
						}
					}
				}
				else
				{
					pos = trackEnd;
				}
			}
		}
		pos = trackEnd;
	}

	std::sort(result.notes.begin(), result.notes.end(),
		[](const ImportedMidiNote& a, const ImportedMidiNote& b)
		{
			if (a.pos != b.pos) { return a.pos < b.pos; }
			return a.key < b.key;
		});

	return result;
}

QString MusicalNotation::slugify(const QString& text, const QString& fallback)
{
	QString out;
	bool lastDash = false;
	for (const QChar ch : text.trimmed().toLower())
	{
		if (ch.isLetterOrNumber())
		{
			out.append(ch);
			lastDash = false;
		}
		else if (!lastDash && !out.isEmpty())
		{
			out.append(QLatin1Char('_'));
			lastDash = true;
		}
	}
	while (out.endsWith(QLatin1Char('_'))) { out.chop(1); }
	return out.isEmpty() ? fallback : out;
}

} // namespace lmms
