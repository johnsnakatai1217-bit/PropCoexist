#pragma once

#include <string>
#include <utility>
#include <vector>

#include <RED4ext/RED4ext.hpp>

// Hooks ResourceDepot::InitializeArchives and converts the replacer mods right after the archives are loaded
namespace Coexist
{
bool Attach(RED4ext::v1::PluginHandle aHandle, const RED4ext::v1::Sdk* aSdk);
void Detach();

// When the game exits normally (RED4ext unloads the plugin): writes the "enabled" of our pools to pools.tsv in the
// CET mod's folder, then removes our pools from IRF's folder, so that they don't stay after PropCoexist is removed.
// The next start reads pools.tsv, so that pools the user turned off stay off
void RemovePools();

// Reads settings.tsv again and writes its weights into the pools written at this start.
// Called from the CET mod (PropCoexistNative.ApplyWeights); the CET mod then makes IRF reload
void ApplyWeights();

// When a converted mod changes vending machines at this start: turns on the PropCoexist-KeepOn-<category> pool of
// every vending machine category that no other enabled pool points to any more, and turns off the ones whose category
// has another enabled pool again (the user turned pools on or off in IRF's screen). Returns each pool written with
// its new enabled. Called from the CET mod when the overlay closes (PropCoexistNative.UpdateKeepOnPools); the CET mod
// then makes IRF reload
std::vector<std::pair<std::string, bool>> UpdateKeepOnPools();
} // namespace Coexist
