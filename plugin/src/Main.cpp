#include <RED4ext/RED4ext.hpp>
#include <RED4ext/RTTITypes.hpp>
#include <RED4ext/Scripting/IScriptable.hpp>

#include "Coexist.hpp"

// PROPCOEXIST_VERSION_* come from project(VERSION) in CMakeLists.txt
#define PROPCOEXIST_NAME "PropCoexist"

namespace
{
// A class with static functions for our CET mod (called as PropCoexistNative.ApplyWeights() and
// PropCoexistNative.UpdateKeepOnPools() in Lua)
struct PropCoexistNative : RED4ext::IScriptable
{
    RED4ext::CClass* GetNativeType();
};

RED4ext::TTypedClass<PropCoexistNative> g_nativeClass("PropCoexistNative");

void ApplyWeights(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, void*, int64_t)
{
    aFrame->code++; // skip ParamEnd
    Coexist::ApplyWeights();
}

// Returns the pools written, separated by spaces: "+name" turned on, "-name" turned off (empty if none)
void UpdateKeepOnPools(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut, int64_t)
{
    aFrame->code++; // skip ParamEnd
    std::string names;
    for (const auto& [name, enabled] : Coexist::UpdateKeepOnPools())
        names += (names.empty() ? "" : " ") + std::string(enabled ? "+" : "-") + name;
    if (aOut)
        *aOut = RED4ext::CString(names.c_str());
}
} // namespace

RED4ext::CClass* PropCoexistNative::GetNativeType()
{
    return &g_nativeClass;
}

RED4EXT_C_EXPORT void RED4EXT_CALL RegisterTypes()
{
    RED4ext::CNamePool::Add("PropCoexistNative");
    g_nativeClass.flags = {.isNative = true};
    RED4ext::CRTTISystem::Get()->RegisterType(&g_nativeClass);
}

RED4EXT_C_EXPORT void RED4EXT_CALL PostRegisterTypes()
{
    auto rtti = RED4ext::CRTTISystem::Get();
    g_nativeClass.parent = rtti->GetClass("IScriptable");
    auto applyWeights = RED4ext::CClassStaticFunction::Create(&g_nativeClass, "ApplyWeights", "ApplyWeights",
                                                              &ApplyWeights, {.isNative = true, .isStatic = true});
    g_nativeClass.RegisterFunction(applyWeights);
    auto updateKeepOnPools =
        RED4ext::CClassStaticFunction::Create(&g_nativeClass, "UpdateKeepOnPools", "UpdateKeepOnPools",
                                              &UpdateKeepOnPools, {.isNative = true, .isStatic = true});
    updateKeepOnPools->SetReturnType("String");
    g_nativeClass.RegisterFunction(updateKeepOnPools);
}

// Entry point called by RED4ext on load and unload
RED4EXT_C_EXPORT bool RED4EXT_CALL Main(RED4ext::v1::PluginHandle aHandle, RED4ext::v1::EMainReason aReason,
                                        const RED4ext::v1::Sdk* aSdk)
{
    switch (aReason)
    {
    case RED4ext::v1::EMainReason::Load:
    {
        // Written to red4ext\logs\propcoexist-<date>.log
        // aSdk->runtime is the game's product version (e.g. 2.5.0 for 2.50)
        const auto* game = aSdk->runtime;
        aSdk->logger->InfoF(aHandle, "%s %d.%d.%d loaded (game %u.%u.%u)", PROPCOEXIST_NAME,
                            PROPCOEXIST_VERSION_MAJOR, PROPCOEXIST_VERSION_MINOR, PROPCOEXIST_VERSION_PATCH,
                            static_cast<unsigned>(game->major), static_cast<unsigned>(game->minor),
                            static_cast<unsigned>(game->patch));
        Coexist::Attach(aHandle, aSdk);
        auto rtti = RED4ext::CRTTISystem::Get();
        rtti->AddRegisterCallback(RegisterTypes);
        rtti->AddPostRegisterCallback(PostRegisterTypes);
        break;
    }
    case RED4ext::v1::EMainReason::Unload:
        // RED4ext unloads the plugins when the game exits normally
        Coexist::RemovePools();
        Coexist::Detach();
        break;
    }

    return true;
}

// Plugin info. The plugin isn't loaded unless runtime matches the running game version
RED4EXT_C_EXPORT void RED4EXT_CALL Query(RED4ext::v1::PluginInfo* aInfo)
{
    aInfo->name = L"PropCoexist";
    aInfo->author = L"johnsnakatai1217-bit";
    aInfo->version =
        RED4EXT_V1_SEMVER(PROPCOEXIST_VERSION_MAJOR, PROPCOEXIST_VERSION_MINOR, PROPCOEXIST_VERSION_PATCH);
    aInfo->runtime = RED4EXT_V1_RUNTIME_VERSION_LATEST;
    aInfo->sdk = RED4EXT_V1_SDK_VERSION_CURRENT;
}

RED4EXT_C_EXPORT uint32_t RED4EXT_CALL Supports()
{
    return RED4EXT_API_VERSION_1;
}
