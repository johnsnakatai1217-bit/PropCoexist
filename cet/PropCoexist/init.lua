-- PropCoexist settings screen
-- state.tsv is written by PropCoexist's RED4ext plugin on every start; settings.tsv is written here.
-- "Convert" takes effect at the next start. Weights take effect at once: the plugin writes them into the pools
-- (PropCoexistNative.ApplyWeights) and IRF reloads them (InfiniteRandomizerFrameworkNative.LoadFromDisk).

-- The same values as in plugin/src/Settings.hpp
local MinWeight, DefaultMaxWeight, DefaultWeight = 0.1, 100.0, 1.0

local rows = {}     -- from state.tsv: { archive, targets, convert (used at this start), pools }
local settings = {} -- by the lowercase archive path: { archive, convert, weight }
local maxWeight = DefaultMaxWeight -- the "max-weight" line in settings.tsv (users may edit it)
local vanilla = false -- the "vanilla" line in settings.tsv: show the vanilla versions of replaced pictures
local stateVanilla = nil -- the "vanilla" line in state.tsv: the value the plugin used at this start (nil if none)
local overlayOpen = false
local irf = nil

local function fields(line)
    local out = {}
    for field in (line .. "\t"):gmatch("([^\t]*)\t") do
        table.insert(out, field)
    end
    return out
end

local function readLines(name)
    local lines = {}
    local file = io.open(name, "r")
    if not file then
        return lines
    end
    for line in file:lines() do
        line = line:gsub("\r$", "")
        if line ~= "" and line:sub(1, 1) ~= "#" then
            table.insert(lines, line)
        end
    end
    file:close()
    return lines
end

-- settings.tsv is read with the same rules as Settings::Parse in the plugin (plugin/src/Settings.cpp): change both.
-- state.tsv is written by Settings::FormatState
local function load()
    settings = {}
    maxWeight = DefaultMaxWeight
    vanilla = false
    for _, line in ipairs(readLines("settings.tsv")) do
        local f = fields(line)
        local number = tonumber(f[2])
        if #f == 2 and f[1] == "max-weight" and number and number >= MinWeight then
            maxWeight = number
        elseif #f == 2 and f[1] == "vanilla" and (f[2] == "0" or f[2] == "1") then
            vanilla = f[2] == "1"
        elseif #f == 3 and (f[1] == "0" or f[1] == "1") and number and f[3] ~= "" then
            settings[f[3]:lower()] = { archive = f[3], convert = f[1] == "1", weight = number }
        end
    end
    for _, s in pairs(settings) do
        s.weight = math.min(math.max(s.weight, MinWeight), maxWeight)
    end

    rows = {}
    stateVanilla = nil
    for _, line in ipairs(readLines("state.tsv")) do
        local f = fields(line)
        if #f == 2 and f[1] == "vanilla" then
            stateVanilla = f[2] == "1"
        elseif #f >= 3 then
            local pools = {}
            for name in (f[4] or ""):gmatch("%S+") do
                table.insert(pools, name)
            end
            table.insert(rows, { archive = f[1], targets = tonumber(f[2]) or 0, convert = f[3] == "1", pools = pools })
            if not settings[f[1]:lower()] then
                settings[f[1]:lower()] = { archive = f[1], convert = true, weight = DefaultWeight }
            end
        end
    end
end

local function save()
    local file = io.open("settings.tsv", "w")
    if not file then
        spdlog.error("cannot write settings.tsv")
        return
    end
    file:write("# PropCoexist settings. convert (1/0)<TAB>weight<TAB>archive\n")
    file:write("# max-weight: the upper limit of the weights. You may edit it while the game is not running\n")
    file:write(string.format("max-weight\t%g\n", maxWeight))
    file:write("# vanilla: show the vanilla versions of replaced pictures (1/0). Takes effect at the next start\n")
    file:write(string.format("vanilla\t%d\n", vanilla and 1 or 0))
    for _, s in pairs(settings) do
        file:write(string.format("%d\t%g\t%s\n", s.convert and 1 or 0, s.weight, s.archive))
    end
    file:close()
end

-- Pools the plugin writes for vending machine categories that would have no enabled pool (vanilla rows only)
local KeepOnPrefix = "PropCoexist-KeepOn-"
local keepOnState = {} -- name -> enabled, for pools written while the game runs (IRF's CET mod may not know them)

local function isKeepOn(name)
    return type(name) == "string" and name:sub(1, #KeepOnPrefix) == KeepOnPrefix
end

-- IRF's screen lists the pools in IRF.sortedRawPoolKeys, which IRF rebuilds when it reloads from disk. The KeepOn
-- pools are left out of that list: they are not a mod the user installed, and turning them off would leave a vending
-- machine category without any pool. IRF itself still reads them from their files
local function hideKeepOnPools()
    local keys = irf and irf.sortedRawPoolKeys
    if type(keys) ~= "table" then
        return
    end
    for i = #keys, 1, -1 do
        if isKeepOn(keys[i]) then
            table.remove(keys, i)
        end
    end
end

-- The categories shown with vanilla versions (their KeepOn pool is on), sorted
local function keepOnCategories()
    local enabled = {}
    local pools = irf and irf.rawPools
    if type(pools) == "table" then
        for name, pool in pairs(pools) do
            if isKeepOn(name) and type(pool) == "table" then
                enabled[name] = pool.enabled == true
            end
        end
    end
    for name, on in pairs(keepOnState) do
        enabled[name] = on
    end
    local categories = {}
    for name, on in pairs(enabled) do
        if on then
            table.insert(categories, name:sub(#KeepOnPrefix + 1))
        end
    end
    table.sort(categories)
    return categories
end

-- The user may have turned pools on or off in IRF's screen: every vending machine category must keep one enabled
-- pool, and its vanilla rows must not mix in once a mod's pool is on again
local function updateKeepOnPools()
    if not (PropCoexistNative and PropCoexistNative.UpdateKeepOnPools) then
        return
    end
    local written = PropCoexistNative.UpdateKeepOnPools()
    if type(written) ~= "string" or written == "" then
        return
    end
    local pools = irf and irf.rawPools
    for sign, name in written:gmatch("([+-])(%S+)") do
        keepOnState[name] = sign == "+"
        if type(pools) == "table" and type(pools[name]) == "table" then
            pools[name].enabled = sign == "+"
        end
    end
    if InfiniteRandomizerFrameworkNative then
        InfiniteRandomizerFrameworkNative.LoadFromDisk()
    end
end

-- Writes a mod's weight into its pools and makes IRF reload them
local function applyWeight(row, weight)
    save()
    if not row.convert then
        return -- no pools at this start; the weight is used at the next start
    end
    if PropCoexistNative then
        PropCoexistNative.ApplyWeights()
    end
    -- IRF's CET mod keeps the pools it read and writes a pool back whole when its screen turns it on or off
    local pools = irf and irf.rawPools
    if pools then
        for _, name in ipairs(row.pools) do
            local pool = pools[name]
            if pool and pool.variants then
                for _, variant in ipairs(pool.variants) do
                    variant.weight = weight
                end
            end
        end
    end
    if InfiniteRandomizerFrameworkNative then
        InfiniteRandomizerFrameworkNative.LoadFromDisk()
    end
end

local function draw()
    -- Fit the window to its contents, up to half the screen height (it scrolls beyond that)
    local _, screenHeight = GetDisplayResolution()
    ImGui.SetNextWindowSizeConstraints(0, 0, 100000, screenHeight * 0.5)
    if not ImGui.Begin("PropCoexist", ImGuiWindowFlags.AlwaysAutoResize) then
        ImGui.End()
        return
    end

    if not PropCoexistNative then
        ImGui.TextWrapped("PropCoexist's RED4ext plugin is not loaded.")
    end
    if #rows == 0 then
        -- Text (not TextWrapped): the window is auto-resized to its content, so wrapping shrinks it to a sliver
        ImGui.Text("No replacer mods to convert were found at this start.")
        ImGui.End()
        return
    end

    local pending = {} -- the settings that differ from the ones used at this start
    local vanillaOn, vanillaToggled = ImGui.Checkbox("Show vanilla versions of replaced pictures", vanilla)
    if vanillaToggled then
        vanilla = vanillaOn
        save()
    end
    if stateVanilla ~= nil and vanilla ~= stateVanilla then
        table.insert(pending, "\"Show vanilla versions\"")
    end

    local convertChanged = false
    if ImGui.BeginTable("Mods", 4, ImGuiTableFlags.SizingFixedFit) then
        ImGui.TableSetupColumn("Convert")
        ImGui.TableSetupColumn("Mod")
        ImGui.TableSetupColumn("Targets")
        ImGui.TableSetupColumn("Weight")
        ImGui.TableHeadersRow()

        for i, row in ipairs(rows) do
            local s = settings[row.archive:lower()]
            ImGui.TableNextRow()

            ImGui.TableSetColumnIndex(0)
            local convert, changed = ImGui.Checkbox("##convert" .. i, s.convert)
            if changed then
                s.convert = convert
                save()
            end

            ImGui.TableSetColumnIndex(1)
            ImGui.Text((row.archive:gsub("^archive\\pc\\mod\\", "")))

            ImGui.TableSetColumnIndex(2)
            ImGui.Text(tostring(row.targets))

            ImGui.TableSetColumnIndex(3)
            -- Room for "100.0" and the - + buttons, in the user's font size
            ImGui.SetNextItemWidth(ImGui.GetFontSize() * 8)
            local weight, edited = ImGui.InputFloat("##weight" .. i, s.weight, 0.5, 1.0, "%.1f",
                ImGuiInputTextFlags.EnterReturnsTrue)
            ImGui.SameLine()
            if ImGui.Button("Reset##weight" .. i) then
                weight, edited = DefaultWeight, true
            end
            if edited then
                weight = math.floor(math.min(math.max(weight, MinWeight), maxWeight) * 10 + 0.5) / 10
                if weight ~= s.weight then
                    s.weight = weight
                    applyWeight(row, weight)
                end
            end

            if s.convert ~= row.convert then
                convertChanged = true
            end
        end
        ImGui.EndTable()
    end
    if convertChanged then
        table.insert(pending, 1, "\"Convert\"")
    end

    ImGui.TextWrapped("Weight: how often the mod's versions appear (each vanilla version has 1). " ..
        "Press Enter after typing. Applies to areas loaded after the change.")
    ImGui.TextWrapped("Vanilla versions off: where mods replace a picture, the mod that wins the load order stays " ..
        "in place of the vanilla picture, and the other mods are added. Takes effect at the next start.")
    local filled = keepOnCategories()
    if #filled > 0 then
        ImGui.TextWrapped("Filled with vanilla machines, since no other pool is on: " .. table.concat(filled, ", "))
    end
    if #pending > 0 then
        ImGui.PushStyleColor(ImGuiCol.Text, 0xFF33CCFF) -- amber (ABGR)
        ImGui.TextWrapped("Restart the game to apply the changes to " .. table.concat(pending, " and ") .. ".")
        ImGui.PopStyleColor()
    end
    ImGui.End()
end

registerForEvent("onInit", function()
    irf = GetMod("InfiniteRandomizerFramework")
    load()
end)

registerForEvent("onOverlayOpen", function()
    overlayOpen = true
    hideKeepOnPools()
end)

registerForEvent("onOverlayClose", function()
    overlayOpen = false
    updateKeepOnPools()
end)

registerForEvent("onDraw", function()
    if overlayOpen then
        hideKeepOnPools() -- again on every frame: IRF rebuilds its list when it reloads from disk
        draw()
    end
end)
