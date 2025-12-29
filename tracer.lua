-- TITLE Original SNES Tracer for BizHawk
-- AUTHOR Marc-Daniel DALEBA
-- DATE 2025-11-13
-- DESC
--   Very laggy and slow (around less than 1 FPS)
--   Glad I managed to modify the code of an existing emulator

local visited = {}

local function generate_address_key(M, X, pc)
	dis = emu.disassemble(pc)
	bytes = memory.read_bytes_as_array(pc, dis.length)
	ins = 0
	for i = 1, dis.length do
		ins = ins * 256
		ins = ins + tonumber(bytes[i])
	end
	return string.format("%d %d %06X %d %X\n", M, X, pc, dis.length, ins)
end

local function add(set_table, M, X, addr)
	local key = generate_address_key(M, X, addr)
	set_table[key] = true
end

local function contains(set_table, M, X, addr)
	local key = generate_address_key(M, X, addr)
	return set_table[key] ~= nil
end

local function remove(set_table, addr)
	local key = generate_address_key(addr)
	set_table[key] = nil
end

local function trace_cpu(addr, val, flags)
	local P = emu.getregister("P")
	local PC = emu.getregister("PC")
	local PBR = emu.getregister("K")
	
	local M = emu.getregister("Flag M")
	local X = emu.getregister("Flag X")
	
	if not contains(visited, M, X, addr) then
		add(visited, M, X, addr)
	end
end

function cleanup()
	local f = io.open("trace_log.txt", "w")
	for addr, _ in pairs(visited) do
    f:write(addr)
	end
	f:close()
end

event.on_bus_exec_any(trace_cpu, 0)
event.onexit(cleanup)

while true do
	emu.frameadvance()
end