/*
 * AssetIndex.h - 3-tier acoustic asset index (project > user > factory) & timbre search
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

#ifndef LMMS_ASSET_INDEX_H
#define LMMS_ASSET_INDEX_H

#include <array>
#include <cstdint>
#include <vector>

#include <QString>
#include <QStringList>

#include "AudioAnalyzer.h"
#include "lmms_export.h"

namespace lmms
{

struct AssetEntry
{
	QString scope;       // "project", "user", "factory"
	QString kind;        // "sample", "preset"
	QString category;    // e.g. "drums", "basses", "TripleOscillator"
	QString name;        // filename or display name
	QString relativePath;
	QString absolutePath;
	QString plugin;      // required plugin name for presets (e.g. "tripleoscillator", "zynaddsubfx")
	bool available = true;
	qint64 mtimeSecs = 0;
	qint64 fileSize = 0;

	bool hasAcoustics = false;
	double durationSec = 0.0;
	float spectralCentroidHz = 0.0f;
	float attackMs = 0.0f;
	float decayMs = 0.0f;
	float harmonicity = 0.0f;
	float crestFactorDb = 0.0f;
	float stereoWidth = 0.0f;
	QString detectedNote;
	std::array<float, 7> bandEnergyRatio{};
	std::array<float, 13> mfcc{};
	QStringList tags;
};

struct AssetSearchQuery
{
	QString query;
	QString scope;      // empty = all
	QString kind;       // "sample", "preset", empty = all
	QString category;   // substring match
	QString brightness; // "dark", "warm", "bright"
	float subMin = -1.0f;
	float decayMaxMs = -1.0f;
	int tonalFilter = -1; // -1 ignore, 1 tonal, 0 noisy
	int limit = 25;
	bool includeUnavailable = false;
};

struct AssetMatchResult
{
	AssetEntry asset;
	float similarity = 0.0f;
};

class LMMS_EXPORT AssetIndex
{
public:
	//! Path to the precomputed factory index file
	static QString factoryIndexPath();

	//! Path to the user global cache index file (~/.cache/codepositor/user-index.yaml)
	static QString userIndexPath();

	//! Path to a project's local gitignored index file (<project>/.codepositor-cache/project-index.yaml)
	static QString projectIndexPath(const QString& projectDir);

	//! Incrementally scan & persist a single directory tier (only re-analyzes changed/new files)
	static std::vector<AssetEntry> updateTierIndex(const QString& indexFilePath,
		const QString& scope, const QStringList& sampleDirs, const QStringList& presetDirs,
		bool forceRebuild = false, bool analyzeAudio = true);

	//! Load & merge all 3 tiers (project > user > factory), lazily refreshing user & project tiers
	static std::vector<AssetEntry> loadMergedIndex(const QString& projectDir = QString(),
		bool refreshUser = true, bool refreshProject = true, bool forceRebuild = false);

	//! Search merged 3-tier index by metadata and acoustic descriptors
	static std::vector<AssetEntry> searchAssets(const AssetSearchQuery& q,
		const QString& projectDir = QString());

	//! Find top-N assets whose acoustic fingerprint best matches a reference audio slice
	static std::vector<AssetMatchResult> matchAssets(const QString& referenceAudioFile,
		const QString& kindFilter = QString(), const QString& categoryFilter = QString(),
		int topN = 10, double startSec = 0.0, double endSec = -1.0,
		const QString& projectDir = QString(), QString* errorOut = nullptr);
};

} // namespace lmms

#endif // LMMS_ASSET_INDEX_H
