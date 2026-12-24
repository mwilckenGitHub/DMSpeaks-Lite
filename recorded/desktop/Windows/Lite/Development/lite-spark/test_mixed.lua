-- The runner pins the shipped scripts and supplies an in-memory, synthetic
-- personal overlay. No generated speech, client directory or actual clock.
local addon,api="DMSpeaksLiteQuest",{}
local function run(source, name)
    assert(load(source, name, "t"))(name,api)
end
run(catalog,addon)
run(index,addon)
local rows=api.recordIndex
local classes={"Druid","Hunter","Mage","Paladin","Priest","Rogue","Shaman","Warlock","Warrior",""}
local races={"Dwarf","Gnome","Human","Night Elf","Orc","Skyborne","Tauren","Troll","Undead",""}
local genders={"male","female",""}
local who,realm={},"Fixture"
function UnitFullName() return "Kelvara",realm end
function UnitClass() return who.c end
function UnitRace() return who.r end
function UnitSex() return who.g=="male" and 2 or who.g=="female" and 3 or nil end
function GetCVar() return "US" end
local login
function CreateFrame()
    return {RegisterEvent=function() end,SetScript=function(_,_,f) login=f end}
end
function api.updateNames() end
DMSpeaksLiteQuestPrefs={useName=true}
local person=("us\000Kelvara\000Fixture"):gsub(".",function(c) return ("%02x"):format(c:byte()) end)
local names,sub={},{}
local function add(id,n)
    local file=rows[id].clips[n].file
    local digest=("%064x"):format(tonumber(id)*1000+n)
    local dest="Name-"..digest..".ogg"
    assert(not sub[dest])
    sub[dest]="Name-"..file
    names[#names+1]=("%s %s %s %d\n"):format(person,file,digest,12000+n)
end
for id,row in pairs(rows) do
    if fixed[id] then add(id,fixed[id]) end
    for _,item in ipairs(row.order) do
        if type(item)=="table" and item.kind=="n" then add(id,item.fallback) end
    end
end
assert(#names==1163)
run(recorded.."\nlocal saved=[=[\n"..table.concat(names).."]=]\n"..overlay,addon)
run(controls,addon)
assert(login)(nil,"PLAYER_LOGIN")
assert(api.lookup("5")[1].file=="5-1.ogg")
run(enable,addon.."Names")
local pending,cursor,playing,complete
function PlaySoundFile(path,channel)
    assert(not pending and channel=="Dialog")
    cursor=cursor+1
    local clip=assert(playing[cursor])
    assert(path:match("[^\\]+$")==clip.file)
    return true,cursor
end
function StopSound() error("unexpected overlap or truncation") end
C_Timer={After=function(delay,fn)
    assert(not pending and delay>0 and delay==playing[cursor].seconds)
    pending=fn
end}
local function queue(seq)
    if not seq then return "" end
    playing,cursor,complete=seq,0,false
    assert(api.playRecording(seq,function(ok) assert(ok and not complete) complete=true end))
    local files={}
    for i,clip in ipairs(seq) do
        assert(cursor==i and not complete and pending)
        files[i]=sub[clip.file] or clip.file
        local fn=pending
        pending=nil
        fn()
    end
    assert(cursor==#seq and not pending and complete)
    return table.concat(files,",")
end
local function caption(row,seq,named)
    if not seq then return "" end
    local text=row.text:gsub("%$[bB]"," "):gsub("%$[gG]([^:;]*):([^;]*);",function(a,b)
        return (who.g=="female" and b or a):match("^%s*(.-)%s*$")
    end)
    local i=0
    return (text:gsub("%$([cCrRnN])",function(token)
        local kind=token:lower()
        if kind=="n" then return named and "Kelvara" or "Adventurer" end
        repeat i=i+1 until not row.order[i] or type(row.order[i])=="table" and row.order[i].kind==kind
        local step=row.order[i]
        local word=kind=="c" and "Traveler" or "Adventurer"
        if step and step.values[who[kind]:lower()] then word=who[kind] end
        return kind==token and word:lower() or word
    end):gsub("%s+"," "):match("^%s*(.-)%s*$"))
end
-- Check individual choices separately, including gender-specific omissions.
who={c="Warrior",r="Orc",g="male"}
local ready,total=api.coverage()
assert(total==1132 and ready>0 and ready<=total,"incorrect personal coverage")
local result={}
for id,row in pairs(rows) do
    local prefs=DMSpeaksLiteQuestPrefs
    prefs.useName=false
    local function stock(kind,value)
        who={[kind]=value}
        result[#result+1]=table.concat({id,kind,value,queue(api.lookup(id))},"\t")
    end
    stock("default","")
    local tested={}
    for _,step in ipairs(row.order) do
        if type(step)=="table" then
            assert(step.values and next(step.values))
            local fallback=false
            for value,clip in pairs(step.values) do
                stock(step.kind,value)
                if step.kind=="g" then tested[value]=true end
                if clip==step.fallback then fallback=true end
            end
            assert(fallback,"unlabeled alternative on "..id)
        end
    end
    if row.fixedGender or next(tested) then
        for _,gender in ipairs({"male","female"}) do
            if not tested[gender] then stock("g",gender) end
        end
    end
    local kinds={g=row.fixedGender~=nil}
    for _,part in ipairs(row.order) do
        if type(part)=="table" then kinds[part.kind]=true end
    end
    local editable=kinds.n or fixed[id]
    if editable or kinds.c or kinds.r or kinds.g then
        for _,c in ipairs(kinds.c and classes or {"Warrior"}) do
        for _,r in ipairs(kinds.r and races or {"Orc"}) do
        for _,g in ipairs(kinds.g and genders or {"female"}) do
            who={c=c,r=r,g=g}
            prefs.useName=false
            local original=api.lookup(id)
            local stock=queue(original)
            result[#result+1]=table.concat({id,c,r,g,"0",stock,caption(row,original,false)},"\t")
            if editable then
                prefs.useName=true
                realm="Other"
                assert(queue(api.lookup(id))==stock,"name leaked to another realm on "..id)
                realm="Fixture"
                local selected=api.lookup(id)
                local personal=queue(selected)
                assert((selected~=nil)==(original~=nil))
                if selected then
                    assert(personal:find("Name-",1,true),id)
                    for i,step in ipairs(row.order) do
                        local n=type(step)=="table" and step.kind=="n" and step.fallback or fixed[id]==step and step
                        if n then
                            assert(sub[selected[i].file]=="Name-"..row.clips[n].file)
                            assert(selected[i].seconds==(12000+n)/48000)
                            assert(api.lookup(id,n)[1].file==row.clips[n].file)
                        else
                            assert(selected[i].file==original[i].file)
                        end
                    end
                end
                result[#result+1]=table.concat({id,c,r,g,"1",personal,caption(row,selected,true)},"\t")
            end
        end end end
    end
end
table.sort(result)
return table.concat(result,"\n")

