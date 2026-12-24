-- Capture only editable rows before the stock sequence loader makes lines private.
local _, Lite=...
Lite.recordIndex=Lite.lines
local editable={}
for _,row in pairs(Lite.lines) do
    for _,step in ipairs(row.order) do
        if type(step)=="table" and step.kind=="n" then
            editable[#editable+1]=row
            break
        end
    end
end
table.sort(editable,function(a,b) return tonumber(a.id)<tonumber(b.id) end)
local function personal(sequence)
    for _,clip in ipairs(sequence or {}) do
        if clip.file:match("^Name%-") then return true end
    end
end
local cache
local function inspect()
    if cache then return cache end
    cache={ready=0}
    for _,row in ipairs(editable) do
        -- Check the actual personal overlay for this character, never start a service.
        local clips=Lite.savedClips(row,{useName=true})
        local saved=personal(clips)
        if saved then cache.ready=cache.ready+1 end
        if saved or not cache.saved then
            local candidate=Lite.savedClips(row,{useName=false})
            if candidate then
                local length=0
                for _,clip in ipairs(candidate) do length=length+clip.seconds end
                if (saved and not cache.saved) or not cache.length or length<cache.length then
                    cache.length,cache.row,cache.saved=length,row,saved
                end
            end
        end
    end
    return cache
end
function Lite.coverage()
    return inspect().ready,#editable
end
function Lite.sample(named)
    local row=inspect().row
    if row then return Lite.chooseRecording(row,{useName=named}) end
end
