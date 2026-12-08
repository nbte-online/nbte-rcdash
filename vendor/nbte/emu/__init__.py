"""Emulator dev tools: they need a running emulator (~/nbtevo_emu/bimmulator) and work on its run dirs.

Safety rules kept by every module here: gdbstub use is limited to breakpoints, register/memory reads and single
steps (never register or call injection); never trace 0x804bd1f4; never send Blk coding PDUs to a running 6WB.
"""
