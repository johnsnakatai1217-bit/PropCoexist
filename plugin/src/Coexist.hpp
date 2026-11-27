#pragma once

#include <RED4ext/RED4ext.hpp>

// Hooks ResourceDepot::InitializeArchives and converts the replacer mods right after the archives are loaded
namespace Coexist
{
bool Attach(RED4ext::v1::PluginHandle aHandle, const RED4ext::v1::Sdk* aSdk);
void Detach();

// Reads settings.tsv again and writes its weights into the pools written at this start.
// Called from the CET mod (PropCoexistNative.ApplyWeights); the CET mod then makes IRF reload
void ApplyWeights();
} // namespace Coexist
