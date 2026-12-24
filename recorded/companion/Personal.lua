-- Private, local overlays. Names are scoped to a single region and realm.
-- The baseline routes and catalog above are never modified.
local fixed = {--[[fixed-clips]]}
local byPlayer = {}
for who, source, digest, frames in saved:gmatch("([0-9a-f]+) ([0-9]+%-[0-9]+%.ogg) ([0-9a-f]+) (%d+)\n") do
    byPlayer[who] = byPlayer[who] or {}
    byPlayer[who][source] = {file="Name-"..digest..".ogg",seconds=tonumber(frames)/48000}
end
local function personalClips()
    local name, realm
    if UnitFullName then name, realm = UnitFullName("player") end
    if not name or name=="" then name=UnitName("player") end
    if not realm or realm=="" then realm=GetRealmName() end
    local region = GetCVar("portal")
    if type(name)~="string" or type(realm)~="string" or type(region)~="string" then return end
    local key = region:lower().."\000"..name.."\000"..realm
    return byPlayer[(key:gsub(".",function(c) return string.format("%02x",c:byte()) end))]
end
local stock, originalLookup = Lite.chooseRecording, Lite.lookup
local function forClips(row,clips)
    if not (row and row.named and clips) then return end
    local selected=stock(row,{useName=false})
    if not selected then return end
    local found=false
    for i,step in ipairs(row.order) do
        if (type(step)=="table" and step.kind=="n") or (type(step)=="number" and fixed[row.id]==step) then
            local replacement=clips[selected[i].file]
            if not replacement then return end
            selected[i]=replacement
            found=true
        end
    end
    if found then return selected end
end
local function personalized(row,prefs)
    if not (row and row.named and prefs and prefs.useName) or prefs.pronunciation then return end
    local ok, clips=pcall(personalClips)
    if ok then return forClips(row,clips) end
end
function Lite.chooseRecording(row,prefs)
    local selected=personalized(row,prefs)
    if selected then return selected end
    return stock(row,{useName=false})
end
function Lite.lookup(id,part)
    if not part then
        local selected=personalized(lines[id],DMSpeaksLiteQuestPrefs)
        if selected then return selected end
    end
    return originalLookup(id,part)
end

-- Index.lua counts explicit slots before the player loads. Extend its report
-- with eligible fixed clips when this overlay is installed on the new pack.
if Lite.coverage and Lite.sample and next(fixed) then
    local coverage, sample = Lite.coverage, Lite.sample
    local function inspect()
        local ready, total, shortest, duration = 0, 0
        local ok, clips = pcall(personalClips)
        for id,index in pairs(fixed) do
            local row = lines[id]
            total = total + 1
            local clip = row and row.clips and row.clips[index]
            local seq = ok and clips and clip and clips[clip.file] and forClips(row,clips)
            if seq then
                ready = ready + 1
                local seconds = 0
                for _,clip in ipairs(seq) do seconds = seconds + clip.seconds end
                if not duration or seconds < duration then shortest, duration = row, seconds end
            end
        end
        return ready, total, shortest
    end
    function Lite.coverage()
        local ready, total = coverage()
        local saved, count = inspect()
        return ready + saved, total + count
    end
    function Lite.sample(named)
        if named then
            local _, _, row = inspect()
            if row then return Lite.chooseRecording(row,{useName=true}) end
        end
        return sample(named)
    end
end
