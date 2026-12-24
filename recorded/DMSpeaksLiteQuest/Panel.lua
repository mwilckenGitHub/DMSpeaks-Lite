local addon, Lite = ...
local events = CreateFrame("Frame")
local panel = CreateFrame("Frame", nil, UIParent)
panel:SetSize(342, 294)
panel:SetPoint("RIGHT", UIParent, "RIGHT", -40, 52)
panel:SetFrameStrata("DIALOG")
panel:SetClampedToScreen(true)
panel:SetMovable(true)
panel:EnableMouse(true)
panel:RegisterForDrag("LeftButton")
panel:SetScript("OnDragStart", function(self) self:StartMoving() end)
panel:SetScript("OnDragStop", function(self) self:StopMovingOrSizing() end)
panel:Hide()

local function fill(x, y, width, height, r, g, b, a)
    local t = panel:CreateTexture(nil, "BACKGROUND")
    t:SetPoint("TOPLEFT", panel, "TOPLEFT", x, -y)
    t:SetSize(width, height)
    t:SetColorTexture(r, g, b, a or 1)
end
fill(0, 0, 342, 294, 0.045, 0.091, 0.104, 0.98)
fill(0, 0, 342, 3, 0.54, 0.90, 0.77)
fill(16, 122, 310, 1, 0.20, 0.32, 0.33)

local function label(text, font, x, y, width, height, r, g, b)
    local f = panel:CreateFontString(nil, "OVERLAY", font)
    f:SetPoint("TOPLEFT", panel, "TOPLEFT", x, -y)
    f:SetSize(width, height)
    f:SetJustifyH("LEFT")
    f:SetJustifyV("MIDDLE")
    f:SetTextColor(r or 1, g or 1, b or 1)
    f:SetText(text)
    return f
end

local function button(text, x, y, w, action)
    local b = CreateFrame("Button", nil, panel, "UIPanelButtonTemplate")
    b:SetPoint("TOPLEFT", panel, "TOPLEFT", x, -y)
    b:SetSize(w, 26)
    b:SetText(text)
    b:SetScript("OnClick", function() action() end)
    return b
end

local function check(text, x, y, w, key)
    local b = CreateFrame("CheckButton", nil, panel, "UICheckButtonTemplate")
    b:SetPoint("TOPLEFT", panel, "TOPLEFT", x, -y)
    b:SetSize(26, 26)
    b:SetHitRectInsets(0, -w, 0, 0)
    label(text, "GameFontHighlight", x + 26, y, w, 26)
    b:SetScript("OnClick", function() Lite.toggle(key) end)
    return b
end

label("DMSpeaks Lite", "GameFontNormalLarge", 16, 11, 274, 24, 0.54, 0.90, 0.77)
local title = label("", "GameFontHighlight", 16, 39, 310, 20)
title:SetWordWrap(false)
local read = button("Read quest", 16, 63, 204, Lite.play)
local stop = button("Stop", 226, 63, 100, Lite.stop)
local named = check("Use my name", 12, 91, 121, "useName")
local auto = check("Read automatically", 163, 91, 137, "auto")

local field
if Lite.recordedDefault and Lite.sample then
    label("Compare recorded greetings", "GameFontNormal", 16, 128, 310, 21, 0.94, 0.72, 0.33)
    button("Adventurer",16,152,152,function() Lite.demo(false) end)
    button("Saved name",174,152,152,function() Lite.demo(true) end)
    button("Settings and coverage",16,193,310,function() panel:Hide() Lite.openOptions() end)
else
label("Compare greetings", "GameFontNormal", 16, 128, 310, 21, 0.54, 0.90, 0.77)
button("Adventurer", 16, 152, 152, function() Lite.demo(false) end)
button("My name", 174, 152, 152, function() Lite.demo(true) end)
label("Pronunciation (leave blank to use your name)", "GameFontHighlightSmall", 16, 186, 310, 18)
field = CreateFrame("EditBox", nil, panel, "InputBoxTemplate")
field:SetPoint("TOPLEFT", panel, "TOPLEFT", 22, -207)
field:SetSize(198, 24)
field:SetAutoFocus(false)
field:SetMaxLetters(48)
local function apply()
    Lite.pronounce(field:GetText())
    field:ClearFocus()
end
button("Save", 226, 206, 100, apply)
field:SetScript("OnEnterPressed", apply)
field:SetScript("OnEscapePressed", function(self) self:ClearFocus() end)
end
local status = label("", "GameFontHighlight", 16, 239, 310, 46, 0.78, 0.86, 0.86)
local close = CreateFrame("Button", nil, panel, "UIPanelCloseButton")
close:SetPoint("TOPRIGHT", panel, "TOPRIGHT", -4, -6)
close:SetScript("OnClick", function()
    if stop:IsEnabled() then Lite.stop() end
    panel:Hide()
end)

local loaded, editing
function Lite.change(prefs, item, playing, message)
    title:SetText(item and item.title ~= "" and item.title or (item and "Quest dialogue" or (Lite.sample and "Try a recording" or "Try a greeting")))
    local conversation = item and (item.event == "GOSSIP_SHOW" or item.event == "QUEST_GREETING")
    read:SetText(conversation and "Read dialogue" or item and "Read quest" or "Play greeting")
    stop:SetEnabled(playing)
    named:SetChecked(prefs.useName and (not Lite.namesOn or Lite.namesOn()) or false)
    auto:SetChecked(prefs.auto)
    if field and editing ~= prefs.pronunciation then
        editing = prefs.pronunciation
        field:SetText(editing or "")
    end
    status:SetText(message)
end

function Lite.openPlayer() panel:Show() end
function Lite.togglePlayer()
    if panel:IsShown() then panel:Hide() else panel:Show() end
end
function Lite.updateNames(enabled)
    named:SetEnabled(enabled)
    named:SetChecked(enabled and DMSpeaksLiteQuestPrefs.useName or false)
end
local function command(input)
    if not loaded then return end
    input = input:lower():match("^%s*(.-)%s*$")
    if Lite.control and Lite.control(input) then return end
    if input == "stop" then Lite.stop() return end
    if input == "reset" then
        panel:ClearAllPoints()
        panel:SetPoint("RIGHT", UIParent, "RIGHT", -40, 52)
    end
    panel:Show()
    if Lite.lookup then
        local id = input:match("^line%s+(w?%d+)$")
        if id then return Lite.audition(id) end
        local line, clip = input:match("^clip%s+(w?%d+)%s+(%d+)$")
        if line then return Lite.audition(line, tonumber(clip)) end
    end
    if input == "read" then Lite.play()
    elseif input == "name" then Lite.demo(true)
    elseif input == "adventurer" then Lite.demo(false) end
end

local openEvent
events:SetScript("OnEvent", function(self, event, value, ...)
    if event == "ADDON_LOADED" then
        if value ~= addon or loaded then return end
        loaded = true
        Lite.initialize()
        SLASH_DMSPEAKSLITEQUEST1 = "/dmlite"
        SLASH_DMSPEAKSLITEQUEST2 = "/dmspeaks"
        SlashCmdList.DMSPEAKSLITEQUEST = command
        self:UnregisterEvent("ADDON_LOADED")
    elseif not loaded then return
    elseif event == "CHAT_MSG_MONSTER_EMOTE" or event == "CHAT_MSG_MONSTER_SAY" then
        if Lite.enabled and not Lite.enabled(event) then return end
        Lite.ambient(event, value, select(1,...), select(11,...))
    elseif event == "QUEST_FINISHED" or event == "GOSSIP_CLOSED" then
        if not openEvent or (event == "GOSSIP_CLOSED") ~= (openEvent == "GOSSIP_SHOW") then return end
        openEvent = nil
        Lite.finish()
        panel:Hide()
    elseif event == "QUEST_DETAIL" or event == "QUEST_PROGRESS" or event == "QUEST_COMPLETE"
        or event == "QUEST_GREETING" or event == "GOSSIP_SHOW" then
        if Lite.enabled and not Lite.enabled(event) then return end
        openEvent = event
        panel:Show()
        Lite.quest(event)
    else
        Lite.playback(event, value)
    end
end)
for _, event in ipairs({
    "ADDON_LOADED", "QUEST_DETAIL", "QUEST_PROGRESS", "QUEST_COMPLETE", "QUEST_FINISHED",
    "VOICE_CHAT_TTS_PLAYBACK_STARTED", "VOICE_CHAT_TTS_PLAYBACK_FINISHED", "VOICE_CHAT_TTS_PLAYBACK_FAILED",
}) do events:RegisterEvent(event) end
if Lite.findRecording then
    for _, event in ipairs({"QUEST_GREETING","GOSSIP_SHOW","GOSSIP_CLOSED"}) do
        events:RegisterEvent(event)
    end
end
if Lite.worldLine then
    events:RegisterEvent("CHAT_MSG_MONSTER_SAY")
    events:RegisterEvent("CHAT_MSG_MONSTER_EMOTE")
end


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
