-- Lua-side SimpleGraphic helpers. Native rendering and platform APIs live in C.
local scriptPath = GetScriptPath()
local runtimePath = scriptPath .. "/../runtime"
package.path = table.concat({
	scriptPath .. "/?.lua",
	runtimePath .. "/lua/?.lua",
	runtimePath .. "/lua/?/init.lua",
	package.path,
}, ";")
arg = arg or {}

function GetRuntimePath()
	return runtimePath
end

function GetUserPath()
	local home = os.getenv("HOME")
	if home then return home .. "/Documents" end
	return nil, "", "HOME is unset"
end

function LoadModule(name, ...)
	if not name:match("%.lua$") then
		name = name .. ".lua"
	end
	local chunk, err = loadfile(name)
	if not chunk then
		error("LoadModule() error loading '" .. name .. "': " .. err)
	end
	return chunk(...)
end

local function protectedResult(ok, ...)
	if ok then
		return nil, ...
	end
	return ...
end

function PCall(func, ...)
	return protectedResult(xpcall(func, debug.traceback, ...))
end

function PLoadModule(name, ...)
	return PCall(LoadModule, name, ...)
end

function ConPrintf(fmt, ...)
	print(string.format(fmt, ...))
end

function ConPrintTable(value)
	for key, item in pairs(value) do
		print(key, item)
	end
end

function ConExecute() end
function ConClear() end
function SetProfiling() end
function GetCloudProvider() end
