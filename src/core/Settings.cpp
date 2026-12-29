/*
 * SPDX-License-Identifier: MIT
 * SPDX-FileCopyrightText: 2026 SEN Labs e.U.
 */
#include "Settings.h"

#include "Providers.h"

#include <algorithm>
#include <cstdlib>
#include <sstream>

namespace basho {

const char*
NetworkLookupName(Settings::NetworkLookup value)
{
	switch (value) {
		case Settings::kAllow: return "allow";
		case Settings::kNever: return "never";
		default: return "ask";
	}
}

const Settings::ProgramRule*
Settings::FindProgram(const std::string& signature) const
{
	for (const ProgramRule& rule : programs) {
		if (rule.signature == signature)
			return &rule;
	}
	return NULL;
}

Granularity
Settings::LimitFor(const std::string& signature) const
{
	const ProgramRule* rule = FindProgram(signature);
	return rule != NULL ? rule->limit : maxPrecision;
}

void
Settings::SetProgram(const std::string& signature, const Granularity& limit)
{
	for (ProgramRule& rule : programs) {
		if (rule.signature == signature) {
			rule.limit = limit;
			return;
		}
	}
	ProgramRule rule;
	rule.signature = signature;
	rule.limit = limit;
	programs.push_back(rule);
}

void
Settings::RemoveProgram(const std::string& signature)
{
	for (auto it = programs.begin(); it != programs.end(); ++it) {
		if (it->signature == signature) {
			programs.erase(it);
			return;
		}
	}
}

std::vector<std::string>
Settings::ProviderIds() const
{
	return providers.empty() ? DefaultProviderIds() : providers;
}

std::vector<std::string>
Settings::ProviderOrder() const
{
	// (what the setting names, in its order, and then every provider that it does not name, in the order of the table of the providers)
	std::vector<std::string> order;
	for (const std::string& id : providerOrder) {
		if (FindProvider(id) != NULL && std::find(order.begin(), order.end(), id) == order.end())
			order.push_back(id);
	}
	for (const Provider& provider : AllProviders()) {
		if (std::find(order.begin(), order.end(), provider.id) == order.end())
			order.push_back(provider.id);
	}
	return order;
}

LocationTracker::Config
Settings::TrackerConfig() const
{
	LocationTracker::Config config;
	config.minMoveKm = minMoveKm;
	config.confirmations = confirmations;
	return config;
}

static int
ClampInt(const std::string& text, int fallback, int low, int high)
{
	char* end = NULL;
	long value = std::strtol(text.c_str(), &end, 10);
	if (end == text.c_str())
		return fallback;
	return (int)std::max<long>(low, std::min<long>(high, value));
}

static double
ClampDouble(const std::string& text, double fallback, double low, double high)
{
	char* end = NULL;
	double value = std::strtod(text.c_str(), &end);
	if (end == text.c_str())
		return fallback;
	return std::max(low, std::min(high, value));
}

Settings
Settings::Parse(const std::string& text)
{
	Settings settings;
	std::map<std::string, std::string> v = ParseKeyValues(text);

	if (v.count("network_lookup")) {
		const std::string& value = v["network_lookup"];
		if (value == "allow")
			settings.networkLookup = kAllow;
		else if (value == "never")
			settings.networkLookup = kNever;
		else
			settings.networkLookup = kAsk;
	}
	if (v.count("providers")) {
		std::istringstream in(v["providers"]);
		std::string id;
		while (in >> id) {
			// (`-name` is a service that is off and has its place in the list; unknown names are kept out: a typo must not leave the list empty and ask nobody)
			const bool off = !id.empty() && id[0] == '-';
			const std::string name = off ? id.substr(1) : id;
			if (FindProvider(name) == NULL)
				continue;
			settings.providerOrder.push_back(name);
			if (!off)
				settings.providers.push_back(name);
		}
	}
	if (v.count("interval_minutes"))
		settings.intervalMinutes = ClampInt(v["interval_minutes"], 30, 5, 1440);
	if (v.count("min_move_km"))
		settings.minMoveKm = ClampDouble(v["min_move_km"], 25, 1, 500);
	if (v.count("confirmations"))
		settings.confirmations = ClampInt(v["confirmations"], 2, 1, 5);
	// (a value that is not understood is a typo, and a typo must not give away more than was meant: it is the coarsest)
	if (v.count("max_precision") && !ParseGranularity(v["max_precision"], &settings.maxPrecision))
		settings.maxPrecision = Granularity::Country();
	// the rules of programs: a line `program <signature> <level>` for each (the same key comes more than once, so they are read line by line)
	{
		std::istringstream lines(text);
		std::string line;
		while (std::getline(lines, line)) {
			std::istringstream words(line);
			std::string key, signature, level;
			if (!(words >> key) || key != "program" || !(words >> signature))
				continue;
			std::getline(words, level);
			Granularity limit;
			// (a level that is not understood is the coarsest that a program can be given, as for max_precision)
			if (!ParseGranularity(level, &limit))
				limit = Granularity::Country();
			settings.SetProgram(signature, limit);
		}
	}
	if (v.count("min_refresh_seconds"))
		settings.minRefreshSeconds = ClampInt(v["min_refresh_seconds"], 60, 10, 3600);
	return settings;
}

std::string
Settings::ToText() const
{
	std::ostringstream out;
	out << "# Basho location server settings. One setting per line: <name> <value>.\n"
		<< "\n"
		<< "# Allow sending this computer's public IP address to a lookup service for approximate location?  ask | allow | never\n"
		<< "network_lookup " << NetworkLookupName(networkLookup) << "\n"
		<< "\n"
		<< "# Lookup services queried in order; prefix with '-' to disable (keeps its position). Available:";
	for (const Provider& provider : AllProviders())
		out << " " << provider.id << (provider.secure ? "" : " (HTTP only — unencrypted, disabled unless listed explicitly)");
	out << "\n";
	out << "providers";
	{
		const std::vector<std::string> on = ProviderIds();
		for (const std::string& id : ProviderOrder())
			out << " " << (std::find(on.begin(), on.end(), id) != on.end() ? "" : "-") << id;
	}
	out << "\n"
		<< "\n"
		<< "# Minutes between automatic lookups (5 to 1440). Network changes also trigger a refresh.\n"
		<< "interval_minutes " << intervalMinutes << "\n"
		<< "\n"
		<< "# A new fix within this radius (km) is treated as the same place (IP geolocation is city-level).\n"
		<< "min_move_km " << minMoveKm << "\n"
		<< "\n"
		<< "# Consecutive lookups that must agree before announcing a location change (1 to 5).\n"
		<< "confirmations " << confirmations << "\n"
		<< "\n"
		<< "# Finest location detail shared with apps: city, region, country (no coordinates), or a radius in km (1 to 1000).\n"
		<< "# Apps can request less precision, never more. Basho always keeps the finest fix internally.\n"
		<< "max_precision " << GranularityName(maxPrecision) << "\n"
		<< "\n"
		<< "# Per-app precision override (<signature> <level>: city, region, country, none, or radius in km). Overrides max_precision for that app:\n"
		<< "# an app can be granted more, less, or no access. Unlisted apps use max_precision. One line per app.\n";
	for (const ProgramRule& rule : programs)
		out << "program " << rule.signature << " " << GranularityName(rule.limit) << "\n";
	out << "\n"
		<< "# Minimum seconds between lookups, regardless of how often apps request a refresh.\n"
		<< "min_refresh_seconds " << minRefreshSeconds << "\n";
	return out.str();
}

}	// namespace basho
