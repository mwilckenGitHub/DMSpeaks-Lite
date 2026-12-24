-- Run in Lua 5.1 only on a disposable installation produced by Setup.
local root, seed = assert(arg[1]), assert(arg[2])
local addon, api = "DMSpeaksLiteQuest", {}
local frames = {}
UIParent, SlashCmdList = {}, {}
local noOp = function() end
local function widget()
    local f = {events={}, handlers={}}
    function f:RegisterEvent(event) self.events[event]=true end
    function f:UnregisterEvent(event) self.events[event]=nil end
    function f:SetScript(event,fn) self.handlers[event]=fn end
    f.CreateFontString, f.CreateTexture = widget, widget
    return setmetatable(f,{__index=function() return noOp end})
end
function CreateFrame()
    local f=widget()
    frames[#frames+1]=f
    return f
end
local function fire(event,value)
    for _,f in ipairs(frames) do
        if f.events[event] then f.handlers.OnEvent(f,event,value) end
    end
end
local first, last, level, guid
function UnitFullName() return first,last end
function UnitName() return first end
function UnitClass() return "Warrior","WARRIOR" end
function UnitRace() return "Orc","Orc" end
function UnitSex() return 2 end
function UnitFactionGroup() return "Horde" end
function UnitLevel() return level end
function UnitGUID() return guid end
function GetCVar(key) if key=="portal" then return "US" end end
DMSpeaksLiteQuestPrefs={auto=true,useName=false,pronunciation="Keep"}
local saved=DMSpeaksLiteQuestPrefs
local shown, reloaded, combat = 0, 0, true
StaticPopupDialogs = {}
function InCombatLockdown() return combat end
function ReloadUI() reloaded=reloaded+1 end
function StaticPopup_Show(which)
    assert(StaticPopupDialogs[which].hideOnEscape)
    shown=shown+1
end
local declared=false
for line in io.lines(root.."/"..addon..".toc") do
    line=line:gsub("\r$","")
    if line:match("^## SavedVariablesPerCharacter:%s*DMSpeaksLiteQuestPrefs%s*$") then declared=true end
    if line:match("^[%w]+%.lua$") then assert(loadfile(root.."/"..line))(addon,api) end
end
assert(declared)
fire("ADDON_LOADED",addon)
assert(SlashCmdList.DMSPEAKSLITEQUEST)
if DMSpeaksLiteQuest_Enable then
    assert(loadfile(root.."Gossip/Enable.lua"))(addon.."Gossip",{})
end
for i=1,math.min(#seed,24) do
    first, last=seed:sub(i),seed:sub(1,i)
    guid="Player-"..i.."-"..seed:sub(1,8)
    level=i
    fire("PLAYER_LOGIN")
    if i==1 then
        fire("PLAYER_ENTERING_WORLD")
        assert(shown==0)
        combat=false
        fire("PLAYER_REGEN_ENABLED")
        fire("PLAYER_ENTERING_WORLD")
        assert(shown==1 and reloaded==0)
        StaticPopupDialogs.DMSPEAKS_LITE_SYNC.OnAccept()
        assert(reloaded==1)
        fire("PLAYER_LOGIN")
        fire("PLAYER_ENTERING_WORLD")
        assert(shown==1 and reloaded==1)
    end
    assert(saved.schema==2 and saved.playerGUID==guid)
    assert(saved.playerName==first and saved.playerRealm==last)
    assert(saved.playerLevel==level and saved.playerClass=="WARRIOR" and saved.playerRace=="Orc")
    assert(saved.playerSex=="male" and saved.playerFaction=="Horde" and saved.playerRegion=="us")
    level=level+1
    fire("PLAYER_LOGOUT")
    assert(saved.playerLevel==level)
    assert(saved.auto and saved.useName==false and saved.pronunciation=="Keep")
end
print("PASS installed TOC, slash command, login/logout, identity, attributes and unchanged preferences")

local visible, painted, npc = false, {}, "42"
function UnitExists(unit) return unit=="npc" and npc~=nil end
function UnitGUID(unit) return unit=="npc" and npc and ("Creature-0-1-2-3-"..npc.."-abcd") or guid end
function SetPortraitTexture(frame,unit)
    assert(unit=="npc")
    frame.Show=function() visible=true end
    frame.Hide=function() visible=false end
    painted[#painted+1]=npc
end
local row={event="GOSSIP_SHOW",recording={npc=npc},key="GOSSIP_SHOW:42:42",title="Gossip"}
local function redraw() api.change(saved,row,false,"") end
api.quest=redraw
fire("GOSSIP_SHOW")
assert(visible and painted[1]=="42")
npc="43"
redraw()
assert(not visible and #painted==1)
row.recording.npc, row.key="43","GOSSIP_SHOW:43:43"
fire("GOSSIP_SHOW")
assert(visible and painted[2]=="43")
fire("GOSSIP_CLOSED")
assert(not visible)
npc=nil
fire("GOSSIP_SHOW")
assert(not visible and #painted==2)
print("PASS native NPC portrait switch, mismatched unit, closed interaction and missing unit")
