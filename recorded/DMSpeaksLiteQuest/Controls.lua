-- Loaded into the same add-on table as Panel.lua. Each extension has its
-- own saved enable state in WoW. No extra process or add-on library needed.
local addon, Lite = ...
local modules = {}
local features = {Quests="Quest dialogue", Gossip="Gossip & greetings",
    World="World dialogue", Names="Player names", Status="Playback status"}
function DMSpeaksLiteQuest_Enable(name)
    for key in pairs(features) do
        if name == addon..key then modules[key] = true end
    end
end
local prefs, options, map, hud
local refresh, drawStatus
local selected
local defaults = {minimapAngle=315, progress="Bar", corner="Bottom right", size=100}
local function choice(value, list)
    for i,v in ipairs(list) do if v==value then return i end end
end
local corners = {"Bottom right","Bottom left","Top left","Top right"}
local modes = {"Bar","Count only","Hidden"}
local function setup(p)
    if type(p.minimapAngle)~="number" or not (p.minimapAngle>=0 and p.minimapAngle<360) then p.minimapAngle=defaults.minimapAngle end
    if not choice(p.progress,modes) then p.progress=defaults.progress end
    if not choice(p.corner,corners) then p.corner=defaults.corner end
    p.size=tonumber(p.size) or defaults.size
    if not (p.size>=25 and p.size<=100) then p.size=defaults.size end
    p.hideMinimap=p.hideMinimap==true
    prefs=p
end
local function position()
    if not map then return end
    local angle=math.rad(prefs.minimapAngle)
    map:ClearAllPoints()
    map:SetPoint("CENTER", Minimap, "CENTER", math.cos(angle)*Minimap:GetWidth()/2,
                 math.sin(angle)*Minimap:GetHeight()/2)
end
local function drag()
    local x,y=GetCursorPosition()
    local cx,cy=Minimap:GetCenter()
    local scale=Minimap:GetEffectiveScale()
    if not cx or not cy or not scale or scale<=0 then return end
    x,y=x/scale-cx,y/scale-cy
    if x*x+y*y<1 then return end
    local a=math.acos(math.max(-1,math.min(1,x/math.sqrt(x*x+y*y))))
    prefs.minimapAngle=math.deg(y<0 and -a or a)%360
    position()
end
local function syncMap()
    if not Minimap then return end
    if not map then
        map=CreateFrame("Button","DMSpeaksLiteQuestMinimapButton",Minimap)
        map:SetSize(31,31)
        map:SetFrameStrata("MEDIUM")
        map:SetFrameLevel(Minimap:GetFrameLevel()+8)
        map:SetHighlightTexture(136477)
        local ring=map:CreateTexture(nil,"OVERLAY")
        ring:SetSize(53,53)
        ring:SetPoint("TOPLEFT")
        ring:SetTexture(136430)
        local back=map:CreateTexture(nil,"BACKGROUND")
        back:SetSize(20,20)
        back:SetPoint("TOPLEFT",7,-5)
        back:SetTexture(136467)
        local face=map:CreateTexture(nil,"ARTWORK")
        face:SetSize(18,18)
        face:SetPoint("TOPLEFT",7,-6)
        face:SetTexture("Interface\\AddOns\\"..addon.."\\Waveform.tga")
        map:RegisterForClicks("LeftButtonUp","RightButtonUp")
        map:RegisterForDrag("LeftButton")
        map:SetScript("OnDragStart",function(self)
            if GameTooltip then GameTooltip:Hide() end
            self:SetScript("OnUpdate",drag)
        end)
        map:SetScript("OnDragStop",function(self) drag() self:SetScript("OnUpdate",nil) end)
        map:SetScript("OnHide",function(self) self:SetScript("OnUpdate",nil) end)
        map:SetScript("OnClick",function(_,key)
            if key=="RightButton" then Lite.togglePlayer() else Lite.openOptions(true) end
        end)
        map:SetScript("OnEnter",function(self)
            if not GameTooltip then return end
            GameTooltip:SetOwner(self,"ANCHOR_LEFT")
            GameTooltip:AddLine("DMSpeaks Lite")
            GameTooltip:AddLine("Left-click for settings",1,1,1)
            GameTooltip:AddLine("Right-click for playback",1,1,1)
            GameTooltip:AddLine("Drag around the minimap",1,1,1)
            GameTooltip:Show()
        end)
        map:SetScript("OnLeave",function() if GameTooltip then GameTooltip:Hide() end end)
        if Minimap.HookScript then Minimap:HookScript("OnSizeChanged",position) end
    end
    position()
    if prefs.hideMinimap then map:Hide() else map:Show() end
end
local function text(parent,value,x,y,width,height,font)
    local line=parent:CreateFontString(nil,"OVERLAY",font or "GameFontHighlight")
    line:SetPoint("TOPLEFT",x,-y)
    line:SetSize(width,height)
    line:SetJustifyH("LEFT")
    line:SetText(value)
    return line
end
local function background(f)
    local t=f:CreateTexture(nil,"BACKGROUND")
    t:SetAllPoints(f)
    t:SetColorTexture(.065,.06,.083,.97)
    local trim=f:CreateTexture(nil,"BORDER")
    trim:SetPoint("TOPLEFT") trim:SetPoint("TOPRIGHT") trim:SetHeight(2)
    trim:SetColorTexture(.94,.72,.33,1)
end
-- Only an active recording ticks. Never present an estimate of desktop fetch
-- progress as a measurement from WoW.
local elapsed,total
local function createStatus()
    hud=CreateFrame("Frame","DMSpeaksLiteQuestProgress",UIParent)
    hud:Hide()
    hud:SetClampedToScreen(true)
    hud:SetFrameStrata("MEDIUM")
    background(hud)
    local readout=text(hud,"",12,3,226,23,"GameFontNormal")
    local bar=CreateFrame("StatusBar",nil,hud)
    bar:SetPoint("TOPLEFT",12,-27)
    bar:SetSize(220,5)
    bar:SetStatusBarTexture("Interface\\Buttons\\WHITE8X8")
    bar:SetStatusBarColor(.94,.72,.33,1)
    local function update()
        local remaining=math.ceil(math.max(0,total-elapsed))
        bar:SetValue(elapsed)
        readout:SetText(string.format("DMSpeaks Lite    %d:%02d left",math.floor(remaining/60),remaining%60))
    end
    hud:SetScript("OnUpdate",function(_,dt)
        local before=elapsed
        elapsed=math.min(total,elapsed+dt)
        if math.floor(before*10)~=math.floor(elapsed*10) then update() end
    end)
    drawStatus=function()
        if not total or total<=0 or prefs.progress=="Hidden" then hud:Hide() return end
        local anchor=(prefs.corner:gsub(" ","")):upper()
        hud:ClearAllPoints()
        hud:SetPoint(anchor,UIParent,anchor,anchor:find("LEFT") and 26 or -26,anchor:find("TOP") and -85 or 116)
        hud:SetScale(prefs.size/100)
        hud:SetSize(244,prefs.progress=="Bar" and 43 or 29)
        if prefs.progress=="Bar" then bar:Show() else bar:Hide() end
        bar:SetMinMaxValues(0,total)
        update()
        hud:Show()
    end
end
function Lite.status(sequence)
    if not modules.Status or not prefs then return end
    if not sequence then
        if hud then hud:Hide() end
        total=nil
        return
    end
    elapsed,total=0,0
    for _,clip in ipairs(sequence) do total=total+clip.seconds end
    if not hud then createStatus() end
    drawStatus()
end
local function buildOptions()
    local f=CreateFrame("Frame","DMSpeaksLiteQuestOptions",UIParent)
    f:Hide()
    f:SetSize(448,479)
    f:SetPoint("CENTER")
    f:SetFrameStrata("DIALOG")
    f:SetClampedToScreen(true)
    f:SetMovable(true) f:EnableMouse(true)
    f:RegisterForDrag("LeftButton")
    f:SetScript("OnDragStart",function(self) self:StartMoving() end)
    f:SetScript("OnDragStop",function(self) self:StopMovingOrSizing() end)
    if UISpecialFrames then table.insert(UISpecialFrames,"DMSpeaksLiteQuestOptions") end
    background(f)
    local function button(caption,x,y,w,fn)
        local b=CreateFrame("Button",nil,f,"UIPanelButtonTemplate")
        b:SetPoint("TOPLEFT",x,-y) b:SetSize(w,26)
        b:SetText(caption)
        b:SetScript("OnClick",function() fn() refresh() end)
        return b
    end
    local function toggle(label,x,y,w,fn)
        local b=CreateFrame("CheckButton",nil,f,"UICheckButtonTemplate")
        b:SetPoint("TOPLEFT",x,-y) b:SetSize(25,25)
        b:SetHitRectInsets(0,-w,0,0)
        text(f,label,x+27,y,w,25)
        b:SetScript("OnClick",function() fn() refresh() end)
        return b
    end
    local logo=f:CreateTexture(nil,"ARTWORK")
    logo:SetPoint("TOPLEFT",17,-12) logo:SetSize(32,32)
    logo:SetTexture("Interface\\AddOns\\"..addon.."\\Mark.tga")
    text(f,"DMSpeaks Lite",59,13,309,28,"GameFontNormalLarge")
    local close=CreateFrame("Button",nil,f,"UIPanelCloseButton")
    close:SetPoint("TOPRIGHT",-4,-5)
    close:SetScript("OnClick",function() f:Hide() end)
    local player=text(f,"",20,48,402,21)
    player:SetWordWrap(false)
    local playback=toggle("Read automatically",17,77,165,function() Lite.toggle("auto") end)
    local names=toggle("Use saved name clips",221,77,185,function() Lite.toggle("useName") end)
    local coverage=text(f,"",20,106,410,38,"GameFontHighlightSmall")
    button("Check coverage",18,147,142,function() selected=true end)
    local reload=button("Sync character",165,147,137,function()
        if ReloadUI and not (InCombatLockdown and InCombatLockdown()) then
            StaticPopup_Show("DMSPEAKS_LITE_SYNC")
        end
    end)
    button("Playback",307,147,121,function() f:Hide() Lite.openPlayer() end)
    text(f,"Display",20,185,220,22,"GameFontNormal")
    local visible=toggle("Show minimap button",17,209,176,function()
        prefs.hideMinimap=not prefs.hideMinimap
        syncMap()
    end)
    button("Reset button",276,209,152,function() Lite.resetMap() end)
    local function cycle(key,values)
        prefs[key]=values[choice(prefs[key],values)%#values+1]
    end
    local progress=button("",18,244,183,function() cycle("progress",modes) end)
    local corner=button("",206,244,141,function() cycle("corner",corners) end)
    local size=button("",352,244,76,function() prefs.size=prefs.size<=25 and 100 or prefs.size-5 end)
    text(f,"Installed content",20,285,320,22,"GameFontNormal")
    local content={}
    for i,k in ipairs({"Quests","Gossip","World","Names","Status"}) do
        content[k]=text(f,"",20+((i-1)%2)*208,310+math.floor((i-1)/2)*23,207,23,"GameFontHighlightSmall")
    end
    text(f,"Choose modules in the AddOn List. Use Fetch names in the desktop app to prepare recordings. Missing names play as Adventurer.",20,381,407,48,"GameFontHighlightSmall")
    button("Done",302,438,126,function() f:Hide() end)
    text(f,"/dmlite map   Restore minimap button",20,440,278,22,"GameFontNormalSmall")
    refresh=function()
        player:SetText("Current character    "..(UnitName("player") or "Waiting for WoW"))
        playback:SetChecked(prefs.auto)
        names:SetChecked(modules.Names and prefs.useName or false)
        names:SetEnabled(modules.Names==true)
        visible:SetChecked(not prefs.hideMinimap)
        reload:SetEnabled(not not (ReloadUI and StaticPopup_Show and StaticPopupDialogs and StaticPopupDialogs.DMSPEAKS_LITE_SYNC and not (InCombatLockdown and InCombatLockdown())))
        if selected then
            local ready,count=Lite.coverage()
            coverage:SetText(string.format("%d of %d editable lines have saved name clips for this character.",ready,count))
        else
            coverage:SetText("Play recorded dialogue with Adventurer or this character's installed name clips. Sync saves your character with a UI reload.")
        end
        progress:SetText("Progress: "..prefs.progress)
        corner:SetText(prefs.corner)
        size:SetText(prefs.size.."%")
        for _,control in ipairs({progress,corner,size}) do control:SetEnabled(modules.Status==true) end
        for key,line in pairs(content) do
            line:SetText((modules[key] and "|cff89d296On|r   " or "|cffb9ae9cOff|r   ")..features[key])
        end
        if drawStatus then drawStatus() end
    end
    options=f
end
function Lite.openOptions(toggle)
    if not prefs then return end
    if not options then buildOptions() end
    if toggle and options:IsShown() then options:Hide() return end
    refresh()
    options:Show()
end
function Lite.resetMap()
    prefs.minimapAngle=defaults.minimapAngle
    prefs.hideMinimap=false
    syncMap()
    if refresh then refresh() end
end
function Lite.control(input)
    if input=="settings" or input=="options" then Lite.openOptions() return true end
    if input=="map" or input=="minimap" then Lite.resetMap() return true end
end
function Lite.enabled(event)
    if event=="GOSSIP_SHOW" or event=="QUEST_GREETING" then return modules.Gossip end
    if event=="CHAT_MSG_MONSTER_SAY" or event=="CHAT_MSG_MONSTER_EMOTE" then return modules.World end
    return modules.Quests
end
local login=CreateFrame("Frame")
login:RegisterEvent("PLAYER_LOGIN")
login:RegisterEvent("PLAYER_ENTERING_WORLD")
login:RegisterEvent("PLAYER_REGEN_ENABLED")
login:RegisterEvent("PLAYER_REGEN_DISABLED")
login:SetScript("OnEvent",function(_,event)
    if event=="PLAYER_LOGIN" or event=="PLAYER_ENTERING_WORLD" then
        setup(DMSpeaksLiteQuestPrefs)
        syncMap()
        Lite.updateNames(modules.Names==true)
    end
    if options and options:IsShown() then refresh() end
end)

-- Recorded edition always falls back to the recorded Adventurer. Old
-- phonetic spellings are retained but cannot force a system voice.
Lite.savedClips=Lite.chooseRecording
local lookup=Lite.lookup
function Lite.chooseRecording(row,settings)
    if modules.Names and settings and settings.useName then
        local sequence=Lite.savedClips(row,{useName=true})
        if sequence then return sequence end
    end
    return Lite.savedClips(row,{useName=false})
end
function Lite.lookup(id,part)
    if part then return lookup(id,part) end
    local row=Lite.recordIndex[id]
    if row then return Lite.chooseRecording(row,prefs) end
end
function Lite.namesOn() return modules.Names==true end
