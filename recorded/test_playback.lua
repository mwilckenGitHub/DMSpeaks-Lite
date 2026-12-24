-- Run from recorded/ with Lua 5.1 or newer. No game, recordings or network required.
local function loadPlayer(file, ...)
    return assert(loadfile(file))(...)
end
local function clip(file)
    return { file=file..".ogg", seconds=0.25 }
end
local row = {
    id="42", npc="8", quest="7", stage="accept", text="$N $R $C $Ghe:she;",
    clips={clip("42-1"),clip("42-2"),clip("42-3"),clip("42-4"),clip("42-5")},
    order={{kind="n",fallback=1,values={}}, {kind="r",fallback=2,values={orc=2}},
           {kind="c",fallback=3,values={warrior=4}}, {kind="g",values={female=5}}}
}
local api={lines={["42"]=row}}
function UnitClass() return "Warrior" end
function UnitRace() return "Orc" end
function UnitSex() return 3 end
function UnitFullName() return "Ava","Example" end
function GetCVar() return "US" end
local base="DMSpeaksLiteQuest/"
loadPlayer(base.."Index.lua","DMSpeaksLiteQuest",api)
loadPlayer(base.."Recorded.lua","DMSpeaksLiteQuest",api)
local personal=assert(io.open("companion/Personal.lua","r"))
local source=personal:read("*a")
personal:close()
local digest=string.rep("b",64)
local key=("us\000Ava\000Example"):gsub(".",function(c) return string.format("%02x",c:byte()) end)
local env="local Lite,lines,saved=...\n"
assert((loadstring or load)(env..source))(api,api.recordIndex,key.." 42-1.ogg "..digest.." 12000\n")
local selected=assert(api.chooseRecording(row,{useName=true}))
assert(#selected==4 and selected[1].file=="Name-"..digest..".ogg")
assert(selected[2].file=="42-2.ogg" and selected[3].file=="42-4.ogg" and selected[4].file=="42-5.ogg")
assert(api.chooseRecording(row,{useName=false})[1].file=="42-1.ogg")
function UnitFullName() return "Ava","Elsewhere" end
assert(api.chooseRecording(row,{useName=true})[1].file=="42-1.ogg")
local pending, plays, done, stopped=nil,0,0,0
function PlaySoundFile(path,channel)
    assert(not pending and channel=="Dialog")
    plays=plays+1
    assert(path:sub(-#selected[plays].file)==selected[plays].file)
    return true, plays
end
function StopSound(handle) assert(handle==plays) stopped=stopped+1 end
C_Timer={After=function(seconds,callback)
    assert(seconds==0.25 and not pending)
    pending=callback
end}
local function advance() local f=pending pending=nil f() end
local function finish(ok) assert(ok) done=done+1 end
assert(api.playRecording(selected,finish))
while pending do advance() end
assert(plays==4 and done==1)
plays=0
local started,session=api.playRecording(selected,finish)
assert(started)
api.stopRecording(session)
advance()
assert(plays==1 and stopped==1 and done==1)
print("PASS personal name, realm isolation, fallback, traits, sequential playback and stop")
