-- Isolated add-on namespace. Only the chosen preferences go into SavedVariables.
local _, Lite = ...
local prefs, current, reading
local greeting = "Welcome back, $n. It's good to see you again."
local readers = {
    QUEST_DETAIL = "GetQuestText",
    QUEST_PROGRESS = "GetProgressText",
    QUEST_COMPLETE = "GetRewardText",
    QUEST_GREETING = "GetGreetingText",
}

local function safe(fn, ...)
    if type(fn) ~= "function" then return end
    local ok, value = pcall(fn, ...)
    if ok then return value end
end

-- Strip presentation codes and tags before Windows text-to-speech can read them as XML.
local function plain(s)
    if type(s) ~= "string" then return "" end
    s = s:gsub("|[Tt][^|]-|[tT]", " "):gsub("|A[^|]-|a", " ")
    s = s:gsub("|H[^|]-|h(.-)|h", "%1"):gsub("|c%x%x%x%x%x%x%x%x", ""):gsub("|r", "")
    s = s:gsub("<[^>]->", " "):gsub("[<>|]", " "):gsub("&", " and ")
    s = s:gsub("[%s%c]+", " "):gsub("^ ", ""):gsub(" $", "")
    return s
end

local function player()
    local name = safe(UnitName, "player")
    if type(name) == "string" and name ~= "" then return name end
end

-- Match exactly the rendered character name as a word, even with accents.
-- One simultaneous pass per token prevents a pronunciation from expanding again.
local word = "[%w_\128-\255]"
local function expand(text, useName)
    local name = player()
    local replacement = useName and name and (prefs.pronunciation or name) or "Adventurer"
    local count = 0
    if name then
        local escaped = name:gsub("([^%w\128-\255])", "%%%1")
        text = text:gsub("%f"..word..escaped.."%f[^%w_\128-\255]", "\001")
    end
    text = text:gsub("%$[nN]%f[^%w_]", "\001")
    text = text:gsub("\001", function() count = count + 1 return replacement end)
    return text, count
end

local function notify(message)
    Lite.change(prefs, current, reading ~= nil, message)
end

local function setting(key, fallback, ...)
    local value = safe(C_TTSSettings and C_TTSSettings[key], ...)
    if type(value) == "number" then return value end
    return fallback
end

local function voice()
    local voices = safe(C_VoiceChat and C_VoiceChat.GetTtsVoices)
    if type(voices) ~= "table" then return end
    local selected = setting("GetVoiceOptionID", -1, Enum and Enum.TtsVoiceType and Enum.TtsVoiceType.Standard or 0)
    local first
    for _, v in ipairs(voices) do
        if type(v.voiceID) == "number" then
            if v.voiceID == selected then return selected end
            first = first or v.voiceID
        end
    end
    return first
end

local function cancel()
    if not reading then return end
    local old = reading
    reading = nil
    if old.recorded then
        if Lite.status then Lite.status() end
        if old.handle then safe(Lite.stopRecording or StopSound, old.handle) end
    else
        safe(C_VoiceChat and C_VoiceChat.StopSpeakingText)
    end
end

local function start(text, label)
    cancel()
    local id = voice()
    if not id or type(C_VoiceChat.SpeakText) ~= "function" then
        notify("No voice available. Check Text to Speech in WoW and your installed voices.")
        return
    end
    local volume = setting("GetSpeechVolume", 100)
    if volume <= 0 then notify("Speech is muted. Raise the volume in WoW's Text to Speech settings.") return end
    local request = {}
    reading = request
    local ok, result = pcall(C_VoiceChat.SpeakText, id, text, setting("GetSpeechRate", 0), volume, false)
    if reading ~= request then return end
    if not ok or result == false then
        reading = nil
        notify("Couldn't start speech. Check WoW's Text to Speech settings and try again.")
        return
    end
    notify(label)
end

local function playSequence(clip)
    cancel()
    local request = {recorded = true}
    reading = request
    local function finished(ok)
        if reading ~= request then return end
        reading = nil
        if Lite.status then Lite.status() end
        notify(ok == false and "Playback interrupted. Check the installed recordings." or "Recording finished.")
    end
    local started, handle = Lite.playRecording(clip, finished)
    if reading ~= request then return true end
    if started then
        request.handle = handle
        if Lite.status then Lite.status(clip) end
        notify("Playing recorded dialogue.")
        return true
    end
    reading = nil
    return false
end

function Lite.audition(id, part)
    local clip, missingBranch = Lite.lookup(id, part)
    if not clip and missingBranch and Lite.sample then return notify("No recording for this character variant.") end
    if not clip and missingBranch and not part then
        local text = Lite.expandTraits(plain(missingBranch))
        if text == "" then return notify("No spoken text available.") end
        return start(expand(text, false), "Reading dialogue with the game voice.")
    end
    if not clip then return notify("No recording at that line or clip number.") end
    if not playSequence(clip) then notify("Could not play the recording.") end
end

function Lite.ambient(...)
    if not prefs.auto or reading or current then return end
    local ok, id = pcall(Lite.worldLine, ...)
    if ok and id then Lite.audition(id) end
end

function Lite.play()
    if not current then return Lite.demo() end
    if current.recording then
        local clip = Lite.chooseRecording(current.recording, prefs, player())
        if clip and playSequence(clip) then return end
    end
    if Lite.sample then return notify("No matching recording for this page and character.") end
    if current.text == "" then return notify("No spoken text available.") end
    local text, count = expand(current.text, prefs.useName)
    start(text, count > 0 and "Reading quest dialogue." or "Reading quest dialogue. No name appears here.")
end

function Lite.demo(useName)
    if useName == nil then useName = prefs.useName end
    if Lite.sample then
        local clip=Lite.sample(useName)
        if not clip or not playSequence(clip) then return notify("Could not play the recorded sample.") end
        if useName then
            for _,part in ipairs(clip) do if part.file:match("^Name%-") then return end end
            notify("No active saved name for this sample. Playing Adventurer.")
        end
        return
    end
    local phrase = expand(greeting, useName)
    start(phrase, phrase)
end

function Lite.stop()
    cancel()
    notify("Stopped.")
end

function Lite.pronounce(value)
    local clean = value:gsub("^%s+", ""):gsub("%s+$", "")
    if #clean > 48 or clean:find("[^%a\128-\255 '%-]") or (clean ~= "" and not clean:find("[%a\128-\255]")) then
        notify("Use letters, spaces, apostrophes or hyphens for the pronunciation.")
        return
    end
    prefs.pronunciation = clean ~= "" and clean or nil
    prefs.useName = true
    notify(clean ~= "" and "Pronunciation saved for this character." or "Using your character's name again.")
end

function Lite.toggle(key)
    if key=="useName" and Lite.namesOn and not Lite.namesOn() then return end
    prefs[key] = not prefs[key]
    if key=="useName" and Lite.sample then
        return notify(prefs.useName and "Using saved names where available, otherwise Adventurer." or "Playing Adventurer.")
    end
    if key == "useName" then
        notify(prefs.useName and "Your name will be read where it appears." or "Your name will be read as Adventurer.")
    else
        notify(prefs.auto and "New quest dialogue will play automatically." or "Press Read quest to start speech.")
    end
end

function Lite.initialize()
    if type(DMSpeaksLiteQuestPrefs) ~= "table" then DMSpeaksLiteQuestPrefs = {} end
    prefs = DMSpeaksLiteQuestPrefs
    prefs.auto = prefs.auto == true
    if prefs.useName == nil and Lite.recordedDefault then prefs.useName = false end
    prefs.useName = prefs.useName ~= false
    if type(prefs.pronunciation) ~= "string" or prefs.pronunciation == "" or #prefs.pronunciation > 48
        or prefs.pronunciation:find("[^%a\128-\255 '%-]") then prefs.pronunciation = nil end
    notify(Lite.sample and "Missing name clips use the recorded Adventurer." or "Compare the same greeting two ways.")
end

function Lite.quest(event)
    local raw
    if event == "GOSSIP_SHOW" then
        raw = safe(C_GossipInfo and C_GossipInfo.GetText)
    else
        raw = safe(_G[readers[event]])
    end
    local text = plain(raw):gsub("%$[bB]", " "):gsub("%s+", " ")
    local key, recording
    if Lite.findRecording then
        local ok, identity, match = pcall(Lite.findRecording, event, raw, player())
        if ok then key, recording = identity, match end
    end
    if Lite.expandTraits then text = Lite.expandTraits(text) end
    if text == "" and not recording then
        cancel()
        current = nil
        notify("No quest dialogue to read on this page.")
        return
    end
    local title
    if event == "GOSSIP_SHOW" or event == "QUEST_GREETING" then
        title = plain(safe(UnitName, "npc"))
    else
        title = plain(safe(GetTitleText))
    end
    if current and current.event == event and current.text == text and current.title == title
        and current.key == key and current.recording == recording then return end
    cancel()
    current = {event = event, title = title, text = text, key = key, recording = recording}
    local _, count = expand(text, prefs.useName)
    if recording and Lite.chooseRecording(recording, prefs, player()) then
        notify("Recording available. Press Read to listen.")
    else
        if Lite.sample then notify("No matching recording for this page and character.")
        else notify(count > 0 and "This dialogue includes your name." or "No player name in this passage.") end
    end
    if prefs.auto then Lite.play() end
end

function Lite.finish()
    cancel()
    current = nil
    notify("Compare the same greeting two ways.")
end

function Lite.playback(event, id)
    if not reading or reading.recorded then return end
    if event == "VOICE_CHAT_TTS_PLAYBACK_STARTED" then
        reading.id = id
    elseif reading.id == id or (not reading.id and event == "VOICE_CHAT_TTS_PLAYBACK_FAILED") then
        reading = nil
        if event == "VOICE_CHAT_TTS_PLAYBACK_FAILED" then
            notify("Speech failed. Check your voice in WoW's Text to Speech settings.")
        else
            notify("Finished. Replay or compare greetings.")
        end
    end
end
