// The H723's flash controller (RM0468 chapter 4) over a memory of one bank of 1 MB. Renode's own model has two
// banks, no busy time, no cut inside an erase, and looks at a write only while PG is set.
using System;

using Antmicro.Renode.Core;
using Antmicro.Renode.Logging.Profiling;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Peripherals.CPU;
using Antmicro.Renode.Peripherals.Memory;

namespace Antmicro.Renode.Peripherals.DriveLink {
    public sealed class Flash : IDoubleWordPeripheral, IKnownSize {
        public Flash(IMachine machine, Bench bench, MappedMemory memory) {
            this.machine = machine;
            this.bench = bench;
            this.memory = memory;
            cells = new byte[memory.Size];
            Array.Fill(cells, (byte)0xFF);
            Show(0, cells.Length);
            Reset();
        }

        public long Size => 0x400;

        /// <summary>Puts a file into the cells, as the ROM bootloader would.</summary>
        public void Load(string path, uint offset) {
            var data = System.IO.File.ReadAllBytes(path);
            data.CopyTo(cells, offset);
            Show((int)offset, data.Length);
        }

        /// <summary>Saves the cells. A write that went past the controller shows here (4.3.9).</summary>
        public void Save(string path) {
            if (!memory.ReadBytes(0, cells.Length).AsSpan().SequenceEqual(cells)) {
                bench.Breach("RM0468 4.5.1", "flash written while its control register is locked");
            }
            System.IO.File.WriteAllBytes(path, cells);
        }

        public void Reset() {
            // An erase that the reset cut stays unfinished (4.3.12).
            erasing = -1;
            control = Lock;
            access = 0x37;
            errors = keys = filled = 0;
            dead = false;
            busyUntil = 0;
        }

        public uint ReadDoubleWord(long offset) {
            Finish();
            switch (offset) {
            case 0x00:
                return access;
            case 0x0C:
                return control;
            case 0x10:
                return errors | (filled != 0 ? 2u : 0) | (busyUntil > 0 ? 5u : 0);
            case 0x18:
                return 1;
            case 0x1C:
                // The factory's option bytes: level 0, IWDG1 started by software (4.4.4, 4.9.8).
                return 0x0006AAD0;
            default:
                bench.Gap($"read of FLASH+0x{offset:X} isn't modelled");
                return 0;
            }
        }

        public void WriteDoubleWord(long offset, uint value) {
            Finish();
            switch (offset) {
            case 0x00:
                access = value & 0x3F;
                break;
            case 0x04:
                WriteKey(value);
                break;
            case 0x0C:
                WriteControl(value);
                break;
            case 0x14:
                errors &= ~value;
                break;
            default:
                bench.Gap($"write of FLASH+0x{offset:X} isn't modelled");
                break;
            }
        }

        private void WriteKey(uint value) {
            // A wrong key, or a second unlock, locks the register until the next reset (4.5.1).
            if (dead || (control & Lock) == 0 || value != (keys == 0 ? 0x45670123u : 0xCDEF89ABu)) {
                bench.Breach("RM0468 4.5.1", $"key 0x{value:X8} out of order");
                dead = true;
                SetControl(control | Lock);
                return;
            }
            keys = (keys + 1) % 2;
            if (keys == 0) {
                SetControl(control & ~Lock);
            }
        }

        private void WriteControl(uint value) {
            if ((control & Lock) != 0) {
                if (value != control) {
                    bench.Breach("RM0468 4.5.1", $"FLASH_CR = 0x{value:X8} while it is locked");
                }
                return;
            }
            if ((value & (Ber | ForceWrite)) != 0) {
                bench.Gap("bank erase and force write aren't modelled");
            }
            SetControl(value & ~Start);
            // Without PG the write buffer is emptied (4.9.4, 4.9.5).
            filled = (value & Pg) == 0 ? 0 : filled;
            if ((value & Start) == 0) {
                return;
            }
            // A sector erase (4.3.10). SNB has three bits, so the bank has no other sector.
            if ((value & Ser) == 0) {
                bench.Breach("RM0468 4.3.10", "START without SER");
                return;
            }
            if ((errors & Incerr) != 0) {
                Error(Pgserr, "4.7.3", "erase with INCERR set");
                return;
            }
            if (busyUntil > 0) {
                bench.Gap("an erase that waits for another operation of the flash");
            }
            erasing = (int)(value >> 8 & 7) * SectorSize;
            // An interrupted erase leaves a part of the sector: here its first half is gone.
            Array.Fill(cells, (byte)0xFF, erasing, SectorSize / 2);
            Show(erasing, SectorSize);
            Busy(bench.Operation("flash-erase", MemoryBase + (uint)erasing) ? double.MaxValue : EraseUs);
        }

        private void OnAccess(ulong pc, MemoryOperation kind, ulong unmapped, ulong address, uint width, ulong value) {
            // The hook outlives a reset: `Save` notices a write while the register is locked.
            var locked = (control & Lock) != 0;
            if (kind != MemoryOperation.MemoryWrite || locked || address - MemoryBase >= (ulong)cells.Length) {
                return;
            }
            Finish();
            var word = (int)(address - MemoryBase) & ~(WordSize - 1);
            // The CPU's write also lands in Renode's memory. The next register access shows the cells again.
            stale = word;
            if ((control & Pg) == 0 || (errors & (Pgserr | Incerr)) != 0) {
                Error(Pgserr, "4.7.3", $"write at 0x{address:X8} without PG, or with PGSERR or INCERR set");
                filled = 0;
                return;
            }
            if (filled != 0 && word != target) {
                Error(Incerr, "4.7.5", $"write at 0x{address:X8} before flash word 0x{MemoryBase + target:X8} is full");
                filled = 0;
                return;
            }
            target = word;
            for (var i = 0; i < width; i++) {
                var at = (int)(address - MemoryBase) - word + i;
                if (at >= WordSize || (filled & 1u << at) != 0) {
                    Error(Strberr, "4.7.4", $"byte 0x{address + (ulong)i:X8} written twice or across a flash word");
                    return;
                }
                filled |= 1u << at;
                buffer[at] = (byte)(value >> 8 * i);
            }
            if (filled == uint.MaxValue) {
                Program();
            }
        }

        private void Program() {
            filled = 0;
            var old = cells.AsSpan(target, WordSize);
            if (old.IndexOfAnyExcept((byte)0xFF) >= 0) {
                // The ECC of the word is lost then (4.3.9).
                bench.Breach("RM0468 4.3.9", $"flash word 0x{MemoryBase + target:X8} programmed twice");
            }
            for (var i = 0; i < WordSize; i++) {
                old[i] &= buffer[i];
            }
            Busy(bench.Operation("flash-program", MemoryBase + (uint)target) ? double.MaxValue : ProgramUs);
        }

        private void Busy(double us) => busyUntil = us == double.MaxValue ? us : bench.NowUs + us;

        private void Finish() {
            if (stale >= 0) {
                Show(stale, WordSize);
                stale = -1;
            }
            if (busyUntil == 0 || busyUntil == double.MaxValue || bench.NowUs < busyUntil) {
                return;
            }
            busyUntil = 0;
            if (erasing >= 0) {
                Array.Fill(cells, (byte)0xFF, erasing, SectorSize);
                Show(erasing, SectorSize);
                erasing = -1;
            }
        }

        private void Error(uint flag, string section, string text) {
            errors |= flag;
            bench.Breach("RM0468 " + section, text);
        }

        private void Show(int offset, int length) => memory.WriteBytes(offset, cells, offset, length);

        private void SetControl(uint value) {
            // Every access to memory costs a call while the hook is on, so it only is while a write can count.
            if (((value ^ control) & Lock) != 0 && machine.SystemBus.TryGetCurrentCPU(out var cpu)) {
                ((TranslationCPU)cpu).SetHookAtMemoryAccess((value & Lock) == 0 ? OnAccess : null);
                // Code that ran before was translated without the hook, so it has to be translated again.
                ((TranslationCPU)cpu).RequestTranslationCacheClearing();
            }
            control = value;
        }

        private const uint MemoryBase = 0x08000000;
        private const int SectorSize = 128 * 1024, WordSize = 32;
        private const uint Lock = 1, Pg = 2, Ser = 4, Ber = 8, ForceWrite = 0x40, Start = 0x80;
        private const uint Pgserr = 1u << 18, Strberr = 1u << 19, Incerr = 1u << 21;
        // Far below the datasheet's times, only so that the firmware sees QW set.
        private const double EraseUs = 2000, ProgramUs = 5;

        private uint control = Lock, access, errors, keys, filled;
        private bool dead;
        private int erasing = -1, target, stale = -1;
        private double busyUntil;
        private readonly byte[] buffer = new byte[WordSize];
        private readonly byte[] cells;
        private readonly IMachine machine;
        private readonly Bench bench;
        private readonly MappedMemory memory;
    }
}
