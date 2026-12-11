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

std::optional<ChordSpec> MusicalNotation::parseChord(const QString& expr, int octave, int inversion)
{
	QString t = expr.trimmed();
	if (t.isEmpty()) { return std::nullopt; }

	// Handle slash bass note (e.g., "C/E")
	std::optional<int> slashBassPc;
	const int slashIdx = t.indexOf(QLatin1Char('/'));
	if (slashIdx > 0)
	{
		slashBassPc = parsePitchClass(t.mid(slashIdx + 1));
		if (!slashBassPc.has_value()) { return std::nullopt; }
		t = t.left(slashIdx).trimmed();
	}

	static const QRegularExpression chordRe(QStringLiteral(R"(^([A-Ga-g][#b]?)(.*)$)"));
	const auto m = chordRe.match(t);
	if (!m.hasMatch()) { return std::nullopt; }

	const QString rootStr = m.captured(1);
	const auto rootPc = parsePitchClass(rootStr);
	if (!rootPc.has_value()) { return std::nullopt; }

	const QString quality = m.captured(2).trimmed();
	const QString qLower = quality.toLower();

	static const std::map<QString, std::vector<int>> s_chords = {
		{QStringLiteral(""), {0, 4, 7}},
		{QStringLiteral("maj"), {0, 4, 7}},
		{QStringLiteral("major"), {0, 4, 7}},
		{QStringLiteral("m"), {0, 3, 7}},
		{QStringLiteral("min"), {0, 3, 7}},
		{QStringLiteral("minor"), {0, 3, 7}},
		{QStringLiteral("dim"), {0, 3, 6}},
		{QStringLiteral("aug"), {0, 4, 8}},
		{QStringLiteral("+"), {0, 4, 8}},
		{QStringLiteral("sus2"), {0, 2, 7}},
		{QStringLiteral("sus4"), {0, 5, 7}},
		{QStringLiteral("sus"), {0, 5, 7}},
		{QStringLiteral("5"), {0, 7}},
		{QStringLiteral("6"), {0, 4, 7, 9}},
		{QStringLiteral("m6"), {0, 3, 7, 9}},
		{QStringLiteral("7"), {0, 4, 7, 10}},
		{QStringLiteral("maj7"), {0, 4, 7, 11}},
		{QStringLiteral("m7"), {0, 3, 7, 10}},
		{QStringLiteral("min7"), {0, 3, 7, 10}},
		{QStringLiteral("mmaj7"), {0, 3, 7, 11}},
		{QStringLiteral("dim7"), {0, 3, 6, 9}},
		{QStringLiteral("m7b5"), {0, 3, 6, 10}},
		{QStringLiteral("add9"), {0, 4, 7, 14}},
		{QStringLiteral("madd9"), {0, 3, 7, 14}},
		{QStringLiteral("9"), {0, 4, 7, 10, 14}},
		{QStringLiteral("maj9"), {0, 4, 7, 11, 14}},
		{QStringLiteral("m9"), {0, 3, 7, 10, 14}},
		{QStringLiteral("11"), {0, 4, 7, 10, 14, 17}},
		{QStringLiteral("13"), {0, 4, 7, 10, 14, 21}}
	};

	std::vector<int> intervals;
	if (const auto it = s_chords.find(qLower); it != s_chords.end())
	{
		intervals = it->second;
	}
	else
	{
		// Fallback to LMMS ChordTable
		const auto& table = InstrumentFunctionNoteStacking::ChordTable::getInstance();
		for (const auto& entry : table.chords())
		{
			if (entry.getName().trimmed().toLower() == qLower)
			{
				for (int i = 0; i < entry.size(); ++i) { intervals.push_back(entry[i]); }
				break;
			}
		}
	}

	if (intervals.empty()) { return std::nullopt; }

	const bool preferFlats = rootStr.contains(QLatin1Char('b'));
	ChordSpec spec;
	spec.rootPitchClass = *rootPc;
	spec.rootName = formatPitchClass(*rootPc, preferFlats);
	spec.chordName = quality.isEmpty() ? QStringLiteral("major") : quality;
	spec.intervals = intervals;

	const int baseMidi = (octave + 1) * 12 + *rootPc;
	for (int iv : intervals)
	{
		spec.midiNotes.push_back(std::clamp(baseMidi + iv, 0, 127));
	}

	const int invCount = std::max(0, inversion);
	for (int i = 0; i < invCount && !spec.midiNotes.empty(); ++i)
	{
		const int lowest = spec.midiNotes.front() + 12;
		spec.midiNotes.erase(spec.midiNotes.begin());
		spec.midiNotes.push_back(std::clamp(lowest, 0, 127));
	}

	if (slashBassPc.has_value())
	{
		int bassMidi = octave * 12 + *slashBassPc;
		while (!spec.midiNotes.empty() && bassMidi >= spec.midiNotes.front())
		{
			bassMidi -= 12;
		}
		if (bassMidi >= 0)
		{
			spec.midiNotes.insert(spec.midiNotes.begin(), bassMidi);
		}
	}

	return spec;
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
