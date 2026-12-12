/*
 * AssetIndex.cpp - 3-tier acoustic asset index (project > user > factory) & timbre search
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

#include "AssetIndex.h"

#include <algorithm>
#include <map>
#include <set>

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <yaml-cpp/yaml.h>

#include "ConfigManager.h"
#include "Plugin.h"
#include "PluginFactory.h"
#include "ProjectYamlFormat.h"

namespace lmms
{

namespace
{

std::string toStd(const QString& s)
{
	const QByteArray b = s.toUtf8();
	return std::string(b.constData(), static_cast<std::size_t>(b.size()));
}

QString toQStr(const std::string& s)
{
	return QString::fromUtf8(s.data(), static_cast<int>(s.size()));
}

QString nodeStr(const YAML::Node& n, const QString& def = QString())
{
	if (!n || !n.IsDefined() || n.IsNull()) { return def; }
	try { return toQStr(n.as<std::string>()); }
	catch (...) { return def; }
}

std::vector<AssetEntry> readIndexFile(const QString& path, const QString& expectedScope = QString())
{
	std::vector<AssetEntry> entries;
	if (!QFileInfo::exists(path)) { return entries; }

	try
	{
		const YAML::Node root = YAML::LoadFile(toStd(path));
		const int fmtVer = root["format_version"] ? root["format_version"].as<int>(1) : 1;
		// Force incremental refresh of older project caches so samples/ & presets/ prefixes are applied
		if (expectedScope == QStringLiteral("project") && fmtVer < 2) { return entries; }
		const YAML::Node items = root["assets"];
		if (!items || !items.IsSequence()) { return entries; }

		for (const auto& n : items)
		{
			if (!n.IsMap()) { continue; }
			AssetEntry e;
			e.scope = nodeStr(n["scope"]);
			e.kind = nodeStr(n["kind"]);
			e.category = nodeStr(n["category"]);
			e.name = nodeStr(n["name"]);
			e.relativePath = nodeStr(n["rel"]);
			e.absolutePath = nodeStr(n["abs"]);
			e.plugin = nodeStr(n["plugin"]);
			e.mtimeSecs = n["mtime"] ? n["mtime"].as<qint64>(0) : 0;
			e.fileSize = n["size"] ? n["size"].as<qint64>(0) : 0;
			e.hasAcoustics = n["acoustics"] ? n["acoustics"].as<bool>(false) : false;

			if (e.hasAcoustics)
			{
				e.durationSec = n["dur"] ? n["dur"].as<double>(0.0) : 0.0;
				e.spectralCentroidHz = n["centroid"] ? n["centroid"].as<float>(0.0f) : 0.0f;
				e.attackMs = n["attack_ms"] ? n["attack_ms"].as<float>(0.0f) : 0.0f;
				e.decayMs = n["decay_ms"] ? n["decay_ms"].as<float>(0.0f) : 0.0f;
				e.harmonicity = n["harmonicity"] ? n["harmonicity"].as<float>(0.0f) : 0.0f;
				e.crestFactorDb = n["crest"] ? n["crest"].as<float>(0.0f) : 0.0f;
				e.stereoWidth = n["width"] ? n["width"].as<float>(0.0f) : 0.0f;
				e.detectedNote = nodeStr(n["note"]);

				if (const YAML::Node b = n["bands"]; b && b.IsSequence())
				{
					for (std::size_t i = 0; i < std::min<std::size_t>(7, b.size()); ++i)
					{
						e.bandEnergyRatio[i] = b[i].as<float>(0.0f);
					}
				}
				if (const YAML::Node m = n["mfcc"]; m && m.IsSequence())
				{
					for (std::size_t i = 0; i < std::min<std::size_t>(13, m.size()); ++i)
					{
						e.mfcc[i] = m[i].as<float>(0.0f);
					}
				}
			}

			if (const YAML::Node tags = n["tags"]; tags && tags.IsSequence())
			{
				for (const auto& t : tags) { e.tags.append(nodeStr(t)); }
			}
			entries.push_back(std::move(e));
		}
	}
	catch (...)
	{
		// Corrupt cache file -> caller will rebuild incrementally
	}
	return entries;
}

void writeIndexFile(const QString& path, const std::vector<AssetEntry>& entries)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	YAML::Node root(YAML::NodeType::Map);
	root["format_version"] = 2;
	YAML::Node items(YAML::NodeType::Sequence);

	for (const auto& e : entries)
	{
		YAML::Node n(YAML::NodeType::Map);
		n["scope"] = toStd(e.scope);
		n["kind"] = toStd(e.kind);
		n["category"] = toStd(e.category);
		n["name"] = toStd(e.name);
		n["rel"] = toStd(e.relativePath);
		if (!e.absolutePath.isEmpty()) { n["abs"] = toStd(e.absolutePath); }
		if (!e.plugin.isEmpty()) { n["plugin"] = toStd(e.plugin); }
		n["mtime"] = e.mtimeSecs;
		n["size"] = e.fileSize;
		n["acoustics"] = e.hasAcoustics;

		if (e.hasAcoustics)
		{
			n["dur"] = e.durationSec;
			n["centroid"] = e.spectralCentroidHz;
			n["attack_ms"] = e.attackMs;
			n["decay_ms"] = e.decayMs;
			n["harmonicity"] = e.harmonicity;
			n["crest"] = e.crestFactorDb;
			n["width"] = e.stereoWidth;
			if (!e.detectedNote.isEmpty()) { n["note"] = toStd(e.detectedNote); }

			YAML::Node bands(YAML::NodeType::Sequence);
			bands.SetStyle(YAML::EmitterStyle::Flow);
			for (float v : e.bandEnergyRatio) { bands.push_back(v); }
			n["bands"] = bands;

			YAML::Node mfcc(YAML::NodeType::Sequence);
			mfcc.SetStyle(YAML::EmitterStyle::Flow);
			for (float v : e.mfcc) { mfcc.push_back(v); }
			n["mfcc"] = mfcc;
		}

		if (!e.tags.isEmpty())
		{
			YAML::Node tags(YAML::NodeType::Sequence);
			tags.SetStyle(YAML::EmitterStyle::Flow);
			for (const QString& t : e.tags) { tags.push_back(toStd(t)); }
			n["tags"] = tags;
		}
		items.push_back(n);
	}

	root["assets"] = items;

	YAML::Emitter out;
	out.SetIndent(2);
	out << root;

	QSaveFile sf(path);
	if (sf.open(QIODevice::WriteOnly | QIODevice::Text))
	{
		sf.write(out.c_str());
		sf.write("\n");
		sf.commit();
	}
}

QString inferPresetPlugin(const AssetEntry& e)
{
	if (e.kind != QStringLiteral("preset")) { return QString(); }
	if (!e.plugin.isEmpty()) { return e.plugin.toLower(); }

	const QString nameLow = e.name.toLower();
	if (nameLow.endsWith(QStringLiteral(".xiz"))) { return QStringLiteral("zynaddsubfx"); }
	if (nameLow.endsWith(QStringLiteral(".ds"))) { return QStringLiteral("audiofileprocessor"); }

	if (!e.absolutePath.isEmpty() && QFileInfo::exists(e.absolutePath))
	{
		if (nameLow.endsWith(QStringLiteral(".preset.yaml")))
		{
			try
			{
				const YAML::Node node = YAML::LoadFile(toStd(e.absolutePath));
				if (node && node.IsMap() && node["instrument"])
				{
					return nodeStr(node["instrument"]).trimmed().toLower();
				}
			}
			catch (...) {}
		}
		else if (nameLow.endsWith(QStringLiteral(".xpf")))
		{
			QFile f(e.absolutePath);
			if (f.open(QIODevice::ReadOnly))
			{
				const QString head = QString::fromUtf8(f.read(4096));
				static const QRegularExpression instRe(QStringLiteral(R"re(<instrument\b[^>]*\bname\s*=\s*"([^"]+)")re"));
				const auto m = instRe.match(head);
				if (m.hasMatch())
				{
					return m.captured(1).trimmed().toLower();
				}
			}
		}
	}

	// Fallback: map LMMS preset directory category name -> plugin descriptor name
	static const std::map<QString, QString> s_catToPlugin = {
		{QStringLiteral("audiofileprocessor"), QStringLiteral("audiofileprocessor")},
		{QStringLiteral("bitinvader"), QStringLiteral("bitinvader")},
		{QStringLiteral("freeboy"), QStringLiteral("freeboy")},
		{QStringLiteral("gigplayer"), QStringLiteral("gigplayer")},
		{QStringLiteral("kicker"), QStringLiteral("kicker")},
		{QStringLiteral("lb302"), QStringLiteral("lb302")},
		{QStringLiteral("mallets"), QStringLiteral("malletsstk")},
		{QStringLiteral("monstro"), QStringLiteral("monstro")},
		{QStringLiteral("nescaline"), QStringLiteral("nes")},
		{QStringLiteral("opulenz"), QStringLiteral("opl2")},
		{QStringLiteral("organic"), QStringLiteral("organic")},
		{QStringLiteral("patman"), QStringLiteral("patman")},
		{QStringLiteral("sf2player"), QStringLiteral("sf2player")},
		{QStringLiteral("sfxr"), QStringLiteral("sfxr")},
		{QStringLiteral("sid"), QStringLiteral("sid")},
		{QStringLiteral("tripleoscillator"), QStringLiteral("tripleoscillator")},
		{QStringLiteral("vibed"), QStringLiteral("vibedstrings")},
		{QStringLiteral("watsyn"), QStringLiteral("watsyn")},
		{QStringLiteral("xpressive"), QStringLiteral("xpressive")},
		{QStringLiteral("zynaddsubfx"), QStringLiteral("zynaddsubfx")}
	};
	const QString catLow = e.category.trimmed().toLower();
	if (const auto it = s_catToPlugin.find(catLow); it != s_catToPlugin.end())
	{
		return it->second;
	}
	return QString();
}

const std::set<QString>& installedInstrumentPlugins()
{
	static std::set<QString> s_installed;
	static bool s_initialized = false;
	if (!s_initialized)
	{
		s_initialized = true;
		PluginFactory::setupSearchPaths();
		const auto descs = getPluginFactory()->descriptors(Plugin::Type::Instrument);
		for (const Plugin::Descriptor* d : descs)
		{
			if (d && d->name)
			{
				s_installed.insert(QString::fromUtf8(d->name).toLower());
			}
		}
	}
	return s_installed;
}

void populateAvailability(AssetEntry& e)
{
	if (e.kind != QStringLiteral("preset"))
	{
		e.available = true;
		return;
	}
	if (e.plugin.isEmpty())
	{
		e.plugin = inferPresetPlugin(e);
	}
	if (e.plugin.isEmpty())
	{
		e.available = true;
		return;
	}
	const auto& installed = installedInstrumentPlugins();
	e.available = installed.empty() || installed.count(e.plugin.toLower()) > 0;
}

void inferMetadataTags(AssetEntry& e)
{
	const QString lowered = (e.category + QLatin1Char(' ') + e.name).toLower();
	for (const char* kw : {"kick", "bassdrum", "snare", "clap", "hihat", "hat", "crash", "ride",
		"tom", "perc", "bass", "sub", "808", "lead", "pad", "arp", "pluck", "bell", "piano",
		"organ", "guitar", "brass", "string", "choir", "fx", "noise", "loop", "drum"})
	{
		const QString tag = QString::fromLatin1(kw);
		if (lowered.contains(tag) && !e.tags.contains(tag))
		{
			e.tags.append(tag);
		}
	}
}

AudioAnalysisReport entryToReport(const AssetEntry& e)
{
	AudioAnalysisReport r;
	r.ok = e.hasAcoustics;
	r.isSilent = !e.hasAcoustics;
	r.durationSec = e.durationSec;
	r.spectralCentroidHz = e.spectralCentroidHz;
	r.attackMs = e.attackMs;
	r.decayMs = e.decayMs;
	r.harmonicity = e.harmonicity;
	r.crestFactorDb = e.crestFactorDb;
	r.stereoWidth = e.stereoWidth;
	r.bandEnergyRatio = e.bandEnergyRatio;
	r.mfcc = e.mfcc;
	return r;
}

} // namespace

QString AssetIndex::factoryIndexPath()
{
	const QFileInfo bundled(QStringLiteral("data:/index/factory-assets.yaml"));
	if (bundled.exists()) { return bundled.absoluteFilePath(); }
	const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
	return QDir(cacheDir).filePath(QStringLiteral("codepositor/factory-assets.yaml"));
}

QString AssetIndex::userIndexPath()
{
	const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
	return QDir(base).filePath(QStringLiteral("codepositor/user-index.yaml"));
}

QString AssetIndex::projectIndexPath(const QString& projectDir)
{
	return QDir(ProjectYamlFormat::resolveProjectRoot(projectDir))
		.filePath(QStringLiteral(".codepositor-cache/project-index.yaml"));
}

std::vector<AssetEntry> AssetIndex::updateTierIndex(const QString& indexFilePath,
	const QString& scope, const QStringList& sampleDirs, const QStringList& presetDirs,
	bool forceRebuild, bool analyzeAudio)
{
	std::map<QString, AssetEntry> existing;
	if (!forceRebuild)
	{
		for (auto& e : readIndexFile(indexFilePath, scope))
		{
			existing[e.absolutePath.isEmpty() ? e.relativePath : e.absolutePath] = std::move(e);
		}
	}

	std::vector<AssetEntry> updated;
	bool dirty = forceRebuild;

	auto scanDir = [&](const QString& rootDir, const QString& kind, const QStringList& filters)
	{
		const QDir base(rootDir);
		if (!base.exists()) { return; }

		QDirIterator it(base.absolutePath(), filters, QDir::Files, QDirIterator::Subdirectories);
		while (it.hasNext())
		{
			const QFileInfo fi(it.next());
			const QString absPath = fi.absoluteFilePath();
			const qint64 mtime = fi.lastModified().toSecsSinceEpoch();
			const qint64 fsize = fi.size();

			if (const auto prev = existing.find(absPath);
				prev != existing.end() && prev->second.mtimeSecs == mtime && prev->second.fileSize == fsize)
			{
				updated.push_back(prev->second);
				continue;
			}

			dirty = true;
			AssetEntry e;
			e.scope = scope;
			e.kind = kind;
			e.absolutePath = absPath;
			const QString relInsideRoot = base.relativeFilePath(absPath);
			if (scope == QStringLiteral("project"))
			{
				const QString prefix = (kind == QStringLiteral("sample"))
					? QStringLiteral("samples/")
					: QStringLiteral("presets/");
				e.relativePath = relInsideRoot.startsWith(prefix) ? relInsideRoot : (prefix + relInsideRoot);
			}
			else
			{
				e.relativePath = relInsideRoot;
			}
			e.name = fi.fileName();
			e.category = relInsideRoot.contains(QLatin1Char('/'))
				? relInsideRoot.section(QLatin1Char('/'), 0, 0)
				: kind;
			e.mtimeSecs = mtime;
			e.fileSize = fsize;
			if (kind == QStringLiteral("preset"))
			{
				e.plugin = inferPresetPlugin(e);
			}

			if (kind == QStringLiteral("sample") && analyzeAudio)
			{
				const AudioAnalysisReport rep = AudioAnalyzer::analyzeFile(absPath);
				if (rep.ok)
				{
					e.hasAcoustics = true;
					e.durationSec = rep.durationSec;
					e.spectralCentroidHz = rep.spectralCentroidHz;
					e.attackMs = rep.attackMs;
					e.decayMs = rep.decayMs;
					e.harmonicity = rep.harmonicity;
					e.crestFactorDb = rep.crestFactorDb;
					e.stereoWidth = rep.stereoWidth;
					e.detectedNote = rep.detectedNote;
					e.bandEnergyRatio = rep.bandEnergyRatio;
					e.mfcc = rep.mfcc;
					e.tags = rep.inferredTags;
				}
			}

			inferMetadataTags(e);
			updated.push_back(std::move(e));
		}
	};

	const QStringList sampleFilters = {
		QStringLiteral("*.wav"), QStringLiteral("*.ogg"), QStringLiteral("*.flac"), QStringLiteral("*.mp3")
	};
	const QStringList presetFilters = {
		QStringLiteral("*.preset.yaml"), QStringLiteral("*.xpf"), QStringLiteral("*.xiz"), QStringLiteral("*.ds")
	};

	for (const QString& d : sampleDirs) { scanDir(d, QStringLiteral("sample"), sampleFilters); }
	for (const QString& d : presetDirs) { scanDir(d, QStringLiteral("preset"), presetFilters); }

	if (updated.size() != existing.size()) { dirty = true; }

	std::sort(updated.begin(), updated.end(),
		[](const AssetEntry& a, const AssetEntry& b) { return a.relativePath < b.relativePath; });

	if (dirty && !indexFilePath.isEmpty())
	{
		writeIndexFile(indexFilePath, updated);
	}
	return updated;
}

std::vector<AssetEntry> AssetIndex::loadMergedIndex(const QString& projectDir,
	bool refreshUser, bool refreshProject, bool forceRebuild)
{
	std::vector<AssetEntry> merged;

	// 1. Project tier (highest priority, incremental on-the-fly so zero project assets are missed)
	if (!projectDir.isEmpty() && ProjectYamlFormat::isProjectPath(projectDir))
	{
		const QString root = ProjectYamlFormat::resolveProjectRoot(projectDir);
		const QString pIdx = projectIndexPath(root);
		const auto projEntries = refreshProject
			? updateTierIndex(pIdx, QStringLiteral("project"),
				{QDir(root).filePath(QStringLiteral("samples"))},
				{QDir(root).filePath(QStringLiteral("presets"))},
				forceRebuild, true)
			: readIndexFile(pIdx);
		merged.insert(merged.end(), projEntries.begin(), projEntries.end());
	}

	// 2. User global tier
	const QString uIdx = userIndexPath();
	QStringList userSampleDirs = {ProjectYamlFormat::globalSamplesDir()};
	QStringList userPresetDirs = {ProjectYamlFormat::globalPresetsDir()};
	if (ConfigManager::inst())
	{
		userSampleDirs.append(ConfigManager::inst()->userSamplesDir());
		userPresetDirs.append(ConfigManager::inst()->userPresetsDir());
	}
	const auto userEntries = refreshUser
		? updateTierIndex(uIdx, QStringLiteral("user"), userSampleDirs, userPresetDirs, forceRebuild, true)
		: readIndexFile(uIdx);
	merged.insert(merged.end(), userEntries.begin(), userEntries.end());

	// 3. Factory tier (prefer precomputed index for 0ms startup; lazy-build metadata if missing)
	const QString fIdx = factoryIndexPath();
	auto factoryEntries = forceRebuild ? std::vector<AssetEntry>{} : readIndexFile(fIdx);
	if (factoryEntries.empty() && ConfigManager::inst())
	{
		factoryEntries = updateTierIndex(fIdx, QStringLiteral("factory"),
			{ConfigManager::inst()->factorySamplesDir()},
			{ConfigManager::inst()->factoryPresetsDir()},
			forceRebuild, false);
	}
	merged.insert(merged.end(), factoryEntries.begin(), factoryEntries.end());

	return merged;
}

std::vector<AssetEntry> AssetIndex::searchAssets(const AssetSearchQuery& q, const QString& projectDir)
{
	const auto all = loadMergedIndex(projectDir, true, true, false);
	std::vector<AssetEntry> hits;

	const QString qLower = q.query.trimmed().toLower();
	const QString catLower = q.category.trimmed().toLower();
	const QString brightLower = q.brightness.trimmed().toLower();

	for (AssetEntry e : all)
	{
		populateAvailability(e);
		if (!q.includeUnavailable && !e.available) { continue; }
		if (!q.scope.isEmpty() && e.scope != q.scope) { continue; }
		if (!q.kind.isEmpty() && e.kind != q.kind) { continue; }
		if (!catLower.isEmpty() && !e.category.toLower().contains(catLower)
			&& !e.relativePath.toLower().contains(catLower))
		{
			continue;
		}
		if (!qLower.isEmpty())
		{
			const bool matchName = e.name.toLower().contains(qLower) || e.relativePath.toLower().contains(qLower);
			bool matchTag = false;
			for (const QString& t : e.tags)
			{
				if (t.toLower().contains(qLower)) { matchTag = true; break; }
			}
			if (!matchName && !matchTag) { continue; }
		}

		if (q.subMin >= 0.0f)
		{
			if (!e.hasAcoustics || (e.bandEnergyRatio[0] + e.bandEnergyRatio[1]) < q.subMin) { continue; }
		}
		if (q.decayMaxMs >= 0.0f)
		{
			if (!e.hasAcoustics || e.decayMs > q.decayMaxMs) { continue; }
		}
		if (!brightLower.isEmpty())
		{
			if (!e.tags.contains(brightLower)) { continue; }
		}
		if (q.tonalFilter == 1 && (!e.hasAcoustics || e.harmonicity < 0.6f)) { continue; }
		if (q.tonalFilter == 0 && (!e.hasAcoustics || e.harmonicity > 0.45f)) { continue; }

		hits.push_back(e);
		if (q.limit > 0 && static_cast<int>(hits.size()) >= q.limit) { break; }
	}

	return hits;
}

std::vector<AssetMatchResult> AssetIndex::matchAssets(const QString& referenceAudioFile,
	const QString& kindFilter, const QString& categoryFilter, int topN,
	double startSec, double endSec, const QString& projectDir, QString* errorOut)
{
	std::vector<AssetMatchResult> results;
	const AudioAnalysisReport refRep = AudioAnalyzer::analyzeFile(referenceAudioFile, startSec, endSec);
	if (!refRep.ok)
	{
		if (errorOut) { *errorOut = refRep.error; }
		return results;
	}

	const auto all = loadMergedIndex(projectDir, true, true, false);
	const QString catLower = categoryFilter.trimmed().toLower();

	for (AssetEntry e : all)
	{
		populateAvailability(e);
		if (!e.available) { continue; }
		if (!e.hasAcoustics) { continue; }
		if (!kindFilter.isEmpty() && e.kind != kindFilter) { continue; }
		if (!catLower.isEmpty() && !e.category.toLower().contains(catLower)
			&& !e.relativePath.toLower().contains(catLower))
		{
			continue;
		}
		const float sim = AudioAnalyzer::timbreSimilarity(refRep, entryToReport(e));
		results.push_back(AssetMatchResult{e, sim});
	}

	std::sort(results.begin(), results.end(),
		[](const AssetMatchResult& a, const AssetMatchResult& b) { return a.similarity > b.similarity; });

	if (topN > 0 && static_cast<int>(results.size()) > topN)
	{
		results.resize(static_cast<std::size_t>(topN));
	}
	return results;
}

} // namespace lmms
