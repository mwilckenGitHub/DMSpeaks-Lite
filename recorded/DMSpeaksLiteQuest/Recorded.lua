-- The complete edition keeps Studio's Ogg files and assembly order.
local addon, Lite = ...
local lines, routes, world = Lite.lines, {}, {}
Lite.lines = nil
Lite.recordedDefault = true
local folder = "Interface\\AddOns\\" .. addon .. "\\Recordings\\"
local events = {
    accept="QUEST_DETAIL", description="QUEST_DETAIL", progress="QUEST_PROGRESS",
    complete="QUEST_COMPLETE", completionText="QUEST_COMPLETE",
    greeting="QUEST_GREETING", gossip="GOSSIP_SHOW"
}

local manual = {["10185"]=true,["1376"]=true,["2461"]=true,["2738"]=true,["9325"]=true,}
local function key(event, id) return event .. ":" .. id end
for _, row in pairs(lines) do
    local event = events[row.stage]
    row.named = row.text:find("%$[nN]") ~= nil
    if event and not manual[row.id] then
        local talk = event=="GOSSIP_SHOW" or event=="QUEST_GREETING"
        local id = talk and row.npc or row.quest
        if id ~= "" then
            local k = key(event, id)
            routes[k] = routes[k] or {}
            table.insert(routes[k], row)
        end
    elseif row.stage=="CHAT_MSG_MONSTER_EMOTE" or row.stage=="CHAT_MSG_MONSTER_SAY" then
        world[key(row.stage,row.npc)] = row
    end
end

local function playerField(fn)
    if type(fn)=="function" then
        local ok, value = pcall(fn, "player")
        if ok then return value end
    end
end

local function traits()
    local sex = playerField(UnitSex)
    return {c=playerField(UnitClass), r=playerField(UnitRace),
        g=sex==3 and "female" or sex==2 and "male" or nil}
end

local function spaces(text)
    return (text:gsub("%$[bB]", " "):gsub("%s+", " "):match("^%s*(.-)%s*$"))
end
local function expand(text, who, name)
    text = text:gsub("%$[gG]([^:;]*):([^;]*);", function(a,b)
        if who.g then return spaces(who.g=="female" and b or a) end
    end)
    return spaces(text:gsub("%$([nNcCrR])", function(k)
        if k:lower()=="n" then return name end
        local v = who[k:lower()]
        if v then return k==k:lower() and v:lower() or v end
    end))
end

function Lite.expandTraits(text)
    -- A missing UnitSex must never send literal gender markup to game speech.
    return (expand(text, traits(), nil):gsub("%$[gG][^:;]*:[^;]*;", ""))
end

local function creature(guid)
    if type(guid)=="string" then
        return guid:match("^Creature%-%d+%-%d+%-%d+%-%d+%-(%d+)%-%x+$")
    end
end

function Lite.findRecording(event, raw, name)
    if GetLocale()~="enUS" then return end
    local npc = creature(UnitGUID("npc"))
    local talk = event=="GOSSIP_SHOW" or event=="QUEST_GREETING"
    if talk and not npc then return end
    local id = talk and npc or GetQuestID()
    if not id then return end
    local k = key(event,id)
    local identity = k .. ":" .. (npc or "")
    local rows = routes[k]
    if not rows then return identity end
    local who = traits()
    local wanted, best, rank, tied = expand(raw,who,name), nil, -1, false
    for _, row in ipairs(rows) do
        if (not row.named or name) and expand(row.text,who,name)==wanted then
            -- A specific quest window wins over the quest cache. Never
            -- resolve a known NPC to someone else's recording.
            local priority = row.npc~="" and 3 or
                (row.stage=="description" or row.stage=="completionText") and 1 or 2
            if priority > rank then
                rank, best, tied = priority, row, false
            elseif priority == rank then
                if row.npc==npc and best.npc~=npc then
                    best, tied = row, false
                elseif row.npc==best.npc then tied=true end
            end
        end
    end
    if best and not tied and (best.npc=="" or best.npc==npc) then return identity,best end
    return identity
end

function Lite.chooseRecording(row,prefs)
    if row.named and prefs.useName then return end
    local who, result = traits(), {}
    if row.fixedGender and row.fixedGender~=who.g then return nil, row.text end
    for _, part in ipairs(row.order) do
        local index = part
        if type(part)=="table" then
            local wanted = who[part.kind]
            local match = wanted and part.values[wanted:lower()]
            -- A recorded male branch is not a neutral fallback. Decide before
            -- starting any clip so game speech can read the entire line once.
            if part.kind=="g" and not match then return nil, row.text end
            index = match or part.fallback
        end
        result[#result+1] = row.clips[index]
    end
    return result
end

function Lite.stopRecording(session)
    session.cancelled = true
    if session.sound then pcall(StopSound,session.sound) end
    session.sound = nil
end

function Lite.playRecording(sequence, finished)
    if type(PlaySoundFile)~="function" or type(StopSound)~="function"
        or not C_Timer or type(C_Timer.After)~="function" then return false end
    local session = {}
    local function advance(n)
        if session.cancelled then return false end
        local clip = sequence[n]
        if not clip then finished(true) return true end
        local ok, played, handle = pcall(PlaySoundFile,folder..clip.file,"Dialog")
        if not ok or not played or not handle then return false end
        session.sound = handle
        if not pcall(C_Timer.After,clip.seconds,function()
            if session.cancelled then return end
            session.sound = nil
            if not advance(n+1) then finished(false) end
        end) then
            Lite.stopRecording(session)
            return false
        end
        return true
    end
    return advance(1),session
end

-- The complete pack can audition even an ambiguous or unattributed line.
function Lite.lookup(id,part)
    local row = lines[id]
    if not row then return end
    if part then
        if row.clips[part] then return {row.clips[part]} end
        return
    end
    return Lite.chooseRecording(row,{useName=false})
end

function Lite.worldLine(event,text,sender,guid)
    local npc = creature(guid)
    if not npc or type(text)~="string" or GetLocale()~="enUS" then return end
    local row = world[key(event,npc)]
    if row then
        local rendered = row.text:gsub("%%s",function() return sender end)
        if spaces(text)==spaces(rendered) or spaces(text)==spaces(row.text) then return row.id end
    end
end
