/*
 * CodepositorCli.h - Command-line interface dispatcher for Codepositor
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

#ifndef LMMS_CODEPOSITOR_CLI_H
#define LMMS_CODEPOSITOR_CLI_H

#include <QStringList>

#include "lmms_export.h"

namespace lmms
{

enum class OutputFormat
{
	Yaml,
	Json
};

class LMMS_EXPORT CodepositorCli
{
public:
	static int run(int argc, char** argv);
	static void printHelp();
	static void printVersion(const char* executableName);
	static QString formatGlobalHelp();
	static QString formatCommandHelp(const QString& cmdName);
	static QString formatAllHelp();

private:
	static int cmdOpen(const QStringList& args);
	static int cmdInit(const QStringList& args);
	static int cmdImport(const QStringList& args);
	static int cmdImportMidi(const QStringList& args);
	static int cmdValidate(const QStringList& args);
	static int cmdInspect(const QStringList& args);
	static int cmdSchema(const QStringList& args);
	static int cmdTheory(const QStringList& args);
	static int cmdGroove(const QStringList& args);
	static int cmdPattern(const QStringList& args);
	static int cmdPreset(const QStringList& args);
	static int cmdListPlugins(const QString& kind, const QStringList& args);
	static int cmdListSamples(const QStringList& args);
	static int cmdListTargets(const QStringList& args);
	static int cmdDescribePlugin(const QStringList& args);
	static int cmdSynth(const QStringList& args);
	static int cmdIndex(const QStringList& args);
	static int cmdSearchAssets(const QStringList& args);
	static int cmdRender(const QStringList& args);
	static int cmdMixReport(const QStringList& args);
	static int cmdAnalyze(const QStringList& args);
	static int cmdAnalyzeRef(const QStringList& args);
	static int cmdMatchAssets(const QStringList& args);
	static int cmdCompare(const QStringList& args);
};

} // namespace lmms

#endif // LMMS_CODEPOSITOR_CLI_H
