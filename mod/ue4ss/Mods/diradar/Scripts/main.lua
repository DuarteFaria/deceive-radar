-- DIRadar: samples every spy twice a second for the spire-scrims live radar and appends one frame per line to
-- Data/radar.jsonl, which dlls/main.dll sends. Spies are read through properties only: calling game functions
-- from here has crashed this server build while it was replicating.
local root = debug.getinfo(1, "S").source:gsub("^@", ""):match("^(.*)[/\\][Ss]cripts[/\\]")
package.path = root .. "/Scripts/?.lua;" .. package.path
local frame = require("frame")

local FRAMES = root .. "/Data/radar.jsonl"
local MAX_BYTES = 256 * 1024
local TERMINAL_SCAN_EVERY = 10

local function log(text) print("[DIRadar] " .. text .. "\n") end
local function valid(object) return object ~= nil and object:IsValid() end
local function name_of(object) return object:GetFName():ToString() end

-- A spy's capsule is its unattached root, so its relative location is its world location.
local function location(actor)
    local root_component = actor.RootComponent
    return root_component.RelativeLocation, root_component.RelativeRotation
end

local function spy_of(spy)
    local at, rotation = location(spy)
    local state, health = spy.PlayerState, spy.HealthComponent
    return {
        address = spy:GetAddress(),
        x = at.X, y = at.Y, z = at.Z - spy.CapsuleComponent.CapsuleHalfHeight, yaw = rotation.Yaw,
        hp = valid(health) and health.Health or 0,
        alive = valid(health) and not health.bIsDead,
        bot = state.bIsABot,
        disguised = valid(spy.DisguiseData.Disguise),
        -- GetPlayerName() returns a temporary string UE4SS reads after it is freed.
        name = state.PlayerNamePrivate:ToString(),
        agent = name_of(spy:GetClass()):match("^BPSpy_([^_]+)") or "",
        faction = state.FactionID,
    }
end

local tracker, calls, last_scene = frame.tracker(), 0, nil

local function sample()
    local state = FindFirstOf("DeceiveIncMatchGameState")
    if not valid(state) then return end
    local map = name_of(state:GetOuter():GetOuter())
    local carrier = state.ObjectiveCarrier
    local match = { map = map, phase = state.GamePhase, carrier = valid(carrier) and carrier:GetAddress() or nil, spies = {}, humans = 0 }
    -- Counted from the player list, not the spies: a human who died has no spy left but is still playing.
    local players = state.PlayerArray
    for i = 1, players:GetArrayNum() do
        local player = players[i]
        if valid(player) and not player.bIsABot then match.humans = match.humans + 1 end
    end
    -- A pawn without a player state is a leftover from the lobby, not a spy in the match.
    for _, spy in ipairs(FindAllOf("Spy") or {}) do
        if valid(spy) and valid(spy.RootComponent) and valid(spy.PlayerState) then match.spies[#match.spies + 1] = spy_of(spy) end
    end
    calls = calls + 1
    local scene = map .. ":" .. match.phase
    if scene ~= last_scene or calls % TERMINAL_SCAN_EVERY == 0 then
        last_scene = scene
        match.terminals = {}
        -- Terminals are attached to their spawners, so this asks the game for the world location: one call per
        -- terminal every 5 s, the same call Hot Balance's `players` makes.
        for _, terminal in ipairs(FindAllOf("BP_VaultUnlockTerminal_C") or {}) do
            if valid(terminal) then
                local at = terminal:K2_GetActorLocation()
                match.terminals[#match.terminals + 1] = { at.X, at.Y, at.Z }
            end
        end
    end
    local line = frame.encode(tracker, match)
    if not line then return end
    local file = io.open(FRAMES, "ab")
    if file:seek("end") > MAX_BYTES then
        file:close()
        file = io.open(FRAMES, "wb")
    end
    file:write(line, "\n")
    file:close()
end

-- Frames written while the mod was not running are stale.
io.open(FRAMES, "wb"):close()
local last_error
LoopAsync(500, function()
    ExecuteInGameThread(function()
        local ok, err = pcall(sample)
        if not ok and err ~= last_error then log("sample failed: " .. tostring(err)) end
        last_error = not ok and err or nil
    end)
    return false
end)
log("sampling; frames go to " .. FRAMES)
