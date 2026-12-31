-- Hyprtester config for the "shipping" group: the example config, as it ships.
-- Only add test necessities here, everything else should come from the example.

local function config_dir()
    local source = debug.getinfo(1, "S").source
    local path = source:sub(1, 1) == "@" and source:sub(2) or source

    if path:sub(1, 1) ~= "/" then
        path = os.getenv("PWD") .. "/" .. path
    end

    return path:match("^(.*)/[^/]*$") or "."
end

-- installed next to us, or in the source tree
local installed = config_dir() .. "/hyprland.lua"
local f = io.open(installed, "r")
if f then
    f:close()
    require(installed)
else
    require(config_dir() .. "/../example/hyprland.lua")
end

hl.config({
    debug = {
        disable_logs = false,
    },
})
