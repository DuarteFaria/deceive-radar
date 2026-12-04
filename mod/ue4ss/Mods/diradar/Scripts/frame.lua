-- Turns a sampled match into one radar frame line (the spire-scrims radar:push contract). Plain tables in,
-- JSON text out, so it runs without the game.
local frame = {}

-- Repeats the roster and terminals this often, so a frame the DLL never sent can't keep them missing.
local KEYFRAME_EVERY = 20
-- spire-scrims rejects the whole push past these.
local MAX_SPIES, MAX_TERMINALS, MAX_MAP = 16, 16, 64

local function quote(text)
    return '"' .. text:gsub('[%c"\\]', function(c) return string.format("\\u%04x", c:byte()) end) .. '"'
end

local function encode(value)
    if type(value) == "string" then return quote(value) end
    if type(value) ~= "table" then return string.format("%d", math.floor(value + 0.5)) end
    local parts = {}
    for index, item in ipairs(value) do parts[index] = encode(item) end
    return "[" .. table.concat(parts, ",") .. "]"
end

-- Player names come from the players; spire-scrims takes at most 32 UTF-16 units.
local function clip(name)
    local ok, clipped = pcall(function()
        local units, cut = 0, 0
        for at, code in utf8.codes(name) do
            units = units + (code > 0xFFFF and 2 or 1)
            if units > 32 then break end
            cut = at + #utf8.char(code) - 1
        end
        return name:sub(1, cut)
    end)
    return ok and clipped or "?"
end

function frame.tracker() return { seq = 0, map = nil } end

-- match = { map, phase, humans, carrier = address?, terminals = {{x, y, z}}? (only when scanned),
--           spies = {{ address, x, y, z, yaw, hp, alive, bot, disguised, name, agent, faction }} }
-- Returns nil when no human is playing: an empty server sends nothing.
function frame.encode(tracker, match)
    if match.map ~= tracker.map then
        tracker.map, tracker.ids, tracker.count, tracker.roster, tracker.terminals = match.map, {}, 0, nil, nil
    end
    if match.humans == 0 then return nil end
    local positions, roster, carrier = {}, {}, -1
    for _, spy in ipairs(match.spies) do
        if #positions == MAX_SPIES then break end
        local id = tracker.ids[spy.address]
        if not id then
            tracker.count = tracker.count + 1
            id = tracker.count
            tracker.ids[spy.address] = id
        end
        if spy.address == match.carrier then carrier = id end
        local flags = (spy.alive and 1 or 0) + (spy.bot and 2 or 0) + (spy.disguised and 4 or 0)
        positions[#positions + 1] = { id, spy.x, spy.y, spy.z, spy.yaw % 360, flags, spy.hp }
        roster[#roster + 1] = { id, clip(spy.name), spy.agent, spy.faction }
    end

    tracker.seq = tracker.seq + 1
    local keyframe = tracker.seq % KEYFRAME_EVERY == 1
    local parts = { '{"map":', quote(match.map:sub(1, MAX_MAP)), ',"ph":', encode(match.phase), ',"s":', encode(tracker.seq),
        ',"c":', encode(carrier), ',"h":', encode(match.humans), ',"p":', encode(positions) }
    local text = encode(roster)
    if keyframe or text ~= tracker.roster then
        tracker.roster = text
        parts[#parts + 1] = ',"r":' .. text
    end
    local moved = false
    if match.terminals then
        text = encode({ table.unpack(match.terminals, 1, math.min(#match.terminals, MAX_TERMINALS)) })
        moved = text ~= tracker.terminals
        tracker.terminals = text
    end
    if tracker.terminals and (keyframe or moved) then parts[#parts + 1] = ',"t":' .. tracker.terminals end
    parts[#parts + 1] = "}"
    return table.concat(parts)
end

return frame
