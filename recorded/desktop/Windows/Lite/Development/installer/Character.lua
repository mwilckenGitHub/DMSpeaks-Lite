
-- The client saves this per character alongside existing playback settings.
-- No game data is sent to the companion or to an external service.
do
    local events = CreateFrame("Frame")
    local function capture()
        local first, last
        if UnitFullName then first, last = UnitFullName("player") end
        if not first or first == "" then first = UnitName("player") end
        if not last or last == "" then last = GetRealmName() end
        if not first or first == "" or not last or last == "" then return end
        local _, class = UnitClass("player")
        local _, race, id = UnitRace("player")
        local sex, level = UnitSex("player"), UnitLevel("player")
        if not class or not race or not level or level < 1 then return end
        local saved = DMSpeaksLiteQuestPrefs
        if type(saved) ~= "table" then return end
        local portal = GetCVar and GetCVar("portal")
        saved.schema = 2
        saved.playerName, saved.playerRealm = first, last
        saved.playerGUID = UnitGUID and UnitGUID("player") or nil
        saved.playerRegion = type(portal) == "string" and portal:lower() or nil
        saved.playerClass, saved.playerLevel = class, level
        saved.playerRace = (id == 95 or id == 96) and "Skyborne" or race
        saved.playerSex = sex == 2 and "male" or sex == 3 and "female" or ""
        saved.playerFaction = UnitFactionGroup and UnitFactionGroup("player") or nil
    end
    events:RegisterEvent("PLAYER_LOGIN")
    events:RegisterEvent("PLAYER_LOGOUT")
    local prompt = "DMSPEAKS_LITE_SYNC"
    local pending = false
    if StaticPopupDialogs and StaticPopup_Show and ReloadUI then
        StaticPopupDialogs[prompt] = {
            text = "DMSpeaks Lite can update this character in the desktop app. Reload the interface now, or let WoW save the details when you log out.",
            button1 = "Reload UI", button2 = "Later",
            OnAccept = function()
                if InCombatLockdown and InCombatLockdown() then return end
                pcall(capture)
                ReloadUI()
            end,
            timeout = 0, whileDead = false, hideOnEscape = true
        }
    end
    events:RegisterEvent("PLAYER_ENTERING_WORLD")
    events:SetScript("OnEvent", function(_, event)
        local saved = DMSpeaksLiteQuestPrefs
        if event == "PLAYER_LOGIN" then
            pending = type(saved) == "table" and (not saved.playerGUID or
                (UnitGUID and saved.playerGUID ~= UnitGUID("player")))
        end
        pcall(capture)
        if not pending or (event ~= "PLAYER_ENTERING_WORLD" and event ~= "PLAYER_REGEN_ENABLED") then return end
        if InCombatLockdown and InCombatLockdown() then
            events:RegisterEvent("PLAYER_REGEN_ENABLED")
            return
        end
        pending = false
        events:UnregisterEvent("PLAYER_REGEN_ENABLED")
        if StaticPopupDialogs and StaticPopupDialogs[prompt] then StaticPopup_Show(prompt) end
    end)
end

-- This file is appended to Panel.lua. Only the game can render a live unit.
-- The desktop model lookup never runs here and no texture gets saved.
do
    local portrait = panel:CreateTexture(nil, "ARTWORK")
    portrait:SetSize(24, 24)
    portrait:SetPoint("TOPLEFT", panel, "TOPLEFT", 16, -36)
    portrait:Hide()
    local function draw(item)
        if not openEvent or not item or item.event ~= openEvent then return false end
        if not SetPortraitTexture or not UnitExists or not UnitExists("npc") then return false end
        local guid = UnitGUID("npc")
        local id = type(guid) == "string" and guid:match("^Creature%-%d+%-%d+%-%d+%-%d+%-(%d+)%-%x+$")
        if not id then return false end
        local row = item.recording
        if row and row.npc and row.npc ~= "" and row.npc ~= id then return false end
        if item.key and item.key:match(":(%d+)$") ~= id then return false end
        portrait:SetTexture(nil)
        return SetPortraitTexture(portrait, "npc") ~= false
    end
    local update = Lite.change
    function Lite.change(prefs, item, playing, message)
        update(prefs, item, playing, message)
        portrait:Hide()
        local ok, visible = pcall(draw, item)
        title:ClearAllPoints()
        title:SetPoint("TOPLEFT", panel, "TOPLEFT", ok and visible and 46 or 16, -39)
        title:SetWidth(ok and visible and 280 or 310)
        if ok and visible then portrait:Show() end
    end
end
