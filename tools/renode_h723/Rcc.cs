// RCC (RM0468 chapter 8) and PWR (chapter 6): reset causes, clock gates, PLLs, supply and voltage scale.
using System;
using System.Collections.Generic;
using System.Linq;

using Antmicro.Renode.Core;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Peripherals.CPU;
using Antmicro.Renode.Peripherals.IRQControllers;
using Antmicro.Renode.Peripherals.Miscellaneous;
using Antmicro.Renode.Peripherals.Timers;

namespace Antmicro.Renode.Peripherals.DriveLink {
    /// <summary>GPIO input 0 is SYSRESETREQ of the core.</summary>
    public sealed class Rcc : IDoubleWordPeripheral, IKnownSize, IGPIOReceiver {
        public Rcc(IMachine machine, Bench bench, CortexM cpu, NVIC nvic, DWT dwt, STM32_Timer timer5) {
            this.bench = bench;
            this.cpu = cpu;
            this.nvic = nvic;
            this.dwt = dwt;
            this.timer5 = timer5;
            bus = machine.SystemBus;
            Reset();
        }

        public long Size => 0x400;

        /// <summary>`peripheral` answers only while its clock is on: bit `bit` of the enable register `enable`.
        /// Its reset bit has the same number (8.7.27 to 8.7.47).</summary>
        public void Gate(IBusPeripheral peripheral, uint enable, int bit) {
            gates.Add((peripheral, enable, bit));
            void Check(string access, long offset) {
                if ((regs[enable / 4] >> bit & 1) == 0 || (regs[(enable - ToReset) / 4] >> bit & 1) != 0) {
                    var name = peripheral.GetName();
                    bench.Breach("RM0468 8.5.10", $"{access} of {name}+0x{offset:X}, clock off or reset");
                }
            }
            void Hook<T>() {
                bus.SetHookAfterPeripheralRead<T>(peripheral, (value, at) => { Check("read", at); return value; });
                bus.SetHookBeforePeripheralWrite<T>(peripheral, (value, at) => { Check("write", at); return value; });
            }
            Hook<byte>();
            Hook<ushort>();
            Hook<uint>();
        }

        /// <summary>To call once, when the platform is complete.</summary>
        public void HookCore() {
            // A region of 4 GB also covers the core's own registers in Renode. On the core those always follow
            // the default map (ARMv7-M B3.5), so its last eighth, from 0xE0000000, is taken out.
            bus.SetHookBeforePeripheralWrite<uint>(nvic, (value, offset) =>
                offset == MpuRasr && (value & 0x3Fu) == 0x3Fu ? value | 0x8000u : value);
        }

        public void OnGPIO(int number, bool value) {
            if (value) {
                bench.RequestReset(ResetCause.Software);
            }
        }

        public void Reset() {
            // Table 52. The flags stay until RMVF, over every reset but a power-on (8.4.4).
            var cause = bench.TakeCause();
            var flags = cause switch {
                ResetCause.PowerOn => 0x00FA0000u,
                ResetCause.Pin => 0x00420000u,
                ResetCause.Software => 0x01420000u,
                _ => 0x04420000u,
            };
            var (kept, backup) = (cause == ResetCause.PowerOn ? 0u : regs[Rsr / 4] & ~(1u << 16), regs[Bdcr / 4]);
            Array.Clear(regs);
            regs[Bdcr / 4] = backup;
            regs[Rsr / 4] = kept | flags;
            regs[Cr / 4] = HsiOn | HsiReady | DomainsReady;
            regs[Hsicfgr / 4] = 0x40000000u;
            regs[Csicfgr / 4] = 0x20000000u;
            regs[Pllckselr / 4] = 0x02020200u;
            regs[Pllcfgr / 4] = 0x01FF0000u;
            regs[0x30 / 4] = regs[0x38 / 4] = regs[0x40 / 4] = 0x01010280u;
            ApplyClocks();
        }

        public uint ReadDoubleWord(long offset) {
            Known(offset);
            return regs[offset / 4];
        }

        public void WriteDoubleWord(long offset, uint value) {
            Known(offset);
            var old = regs[offset / 4];
            if (offset == Cfgr && (value & Timpre) != 0 || offset == Pllcfgr && (value & FractionsOn) != 0) {
                bench.Gap($"RCC+0x{offset:X} = 0x{value:X8}");
            }
            if (offset >= FirstReset && offset <= LastReset) {
                var rising = value & ~old;
                foreach (var gate in gates.Where(g => g.Enable == offset + ToReset && (rising >> g.Bit & 1) != 0)) {
                    gate.Peripheral.Reset();
                }
            }
            switch (offset) {
            case Cr:
                value = WriteControl(old, value);
                break;
            case Cfgr:
                // SWS follows SW once that clock is ready (8.7.6).
                value &= ~0x38u;
                value |= (regs[Cr / 4] >> SourceReady[value & 7] & 1) != 0 ? (value & 7) << 3 : old & 0x38u;
                if ((value >> 3 & 7) != (value & 7)) {
                    bench.Breach("RM0468 8.7.6", $"system clock {value & 7} selected before it is ready");
                }
                break;
            case Pllckselr:
            case Pllcfgr:
            case >= 0x30 and <= 0x44:
                CheckPlls(offset, old ^ value);
                break;
            case Rsr:
                // RMVF clears the flags (8.7.38). They are read only.
                value = (value & 1u << 16) != 0 ? 1u << 16 : old & ~(1u << 16);
                break;
            }
            regs[offset / 4] = value;
            if (offset <= LastClock) {
                ApplyClocks();
            }
        }

        /// <summary>The kernel clock of USART2, 3, 4, 5, 7 and 8 (8.7.20).</summary>
        public ulong Usart3Hz => (regs[0x54 / 4] & 7) switch {
            0 => BusHz(regs[0x1C / 4] >> 4),
            1 => PllHz(2, 16),
            2 => PllHz(3, 16),
            3 => HsiHz,
            4 => CsiHz,
            _ => 0,
        };

        public ulong CoreHz => SystemHz >> Shift(regs[0x18 / 4] >> 8);

        private uint WriteControl(uint old, uint value) {
            // An oscillator or PLL that something uses doesn't turn off (8.7.2).
            var source = regs[Cfgr / 4] >> 3 & 7;
            var pllSource = regs[Pllckselr / 4] & 3;
            var pllOn = (old & 0x15000000u) != 0;
            Refuse(ref value, old, 1u << new[] { 0, 7, 16, 24 }[source], "the system clock");
            if (pllOn && pllSource < 3) {
                Refuse(ref value, old, 1u << new[] { 0, 7, 16 }[pllSource], "a PLL's input");
            }
            // Every clock is ready at once.
            foreach (var (on, ready) in new[] { (0, 2), (7, 8), (12, 13), (16, 17), (24, 25), (26, 27), (28, 29) }) {
                value = (value & ~(1u << ready)) | (value >> on & 1) << ready;
            }
            foreach (var pll in new[] { 24, 26, 28 }) {
                if ((value & ~old & 1u << pll) != 0 && PllInputHz == 0) {
                    bench.Breach("RM0468 8.5.5", $"PLL{pll / 2 - 11} on without its input clock");
                    value &= ~(2u << pll);
                }
            }
            return value | DomainsReady;
        }

        private void Refuse(ref uint value, uint old, uint mask, string use) {
            if ((old & ~value & mask) != 0) {
                bench.Breach("RM0468 8.7.2", $"{use} turned off (CR bits 0x{mask:X})");
                value |= mask;
            }
        }

        private void CheckPlls(long offset, uint changed) {
            // Each field can be written only while its PLL is off (8.7.10 to 8.7.16), but the fraction any time.
            for (var pll = 1; pll <= 3; pll++) {
                var mask = offset switch {
                    Pllckselr => 3u | 0x3F0u << 8 * (pll - 1),
                    Pllcfgr => 0xFu << 4 * (pll - 1) & ~(1u << 4 * (pll - 1)) | 7u << 16 + 3 * (pll - 1),
                    _ => offset == 0x28 + 8 * pll ? uint.MaxValue : 0u,
                };
                if ((changed & mask) != 0 && (regs[Cr / 4] & 3u << 22 + 2 * pll) != 0) {
                    bench.Breach("RM0468 8.5.5", $"PLL{pll} set up while it is on (RCC+0x{offset:X})");
                }
            }
        }

        private void ApplyClocks() {
            var core = CoreHz;
            if (core == 0) {
                return;
            }
            // A bus access takes several cycles, which Renode doesn't count: four cycles for an instruction.
            cpu.PerformanceInMips = (uint)(core / 4000000);
            nvic.Frequency = core;
            dwt.Frequency = core;
            var apb1 = regs[0x1C / 4] >> 4;
            // The timers run at twice a divided bus clock (table 53, TIMPRE = 0).
            timer5.Frequency = BusHz(apb1) * ((apb1 & 4) != 0 ? 2u : 1u);
        }

        private void Known(long offset) {
            if (offset % 4 != 0 || offset > 0x11C || offset is 0x14 or 0x24 or 0x48 or 0x5C or 0x6C or 0x78) {
                bench.Gap($"RCC+0x{offset:X} isn't modelled");
            }
        }

        /// <summary>A bus behind HPRE and its own prescaler field (8.7.7, 8.7.8).</summary>
        private ulong BusHz(uint field) =>
            CoreHz >> Shift(regs[0x18 / 4]) >> ((field & 4) != 0 ? (int)(field & 3) + 1 : 0);

        /// <summary>D1CPRE and HPRE: 8 to 11 divide by 2 to 16, 12 to 15 by 64 to 512 (8.7.7).</summary>
        private static int Shift(uint field) => (field & 8) == 0 ? 0 : (int)(field & 7) + ((field & 4) == 0 ? 1 : 2);

        private ulong HsiHz => HsiReset >> (int)(regs[Cr / 4] >> 3 & 3);

        private ulong SystemHz => (regs[Cfgr / 4] >> 3 & 7) switch {
            0 => HsiHz,
            1 => CsiHz,
            2 => HseHz,
            _ => PllHz(1, 9),
        };

        private ulong PllInputHz {
            get {
                var source = regs[Pllckselr / 4] & 3;
                var ready = source < 3 && (regs[Cr / 4] >> SourceReady[source] & 1) != 0;
                return ready ? new[] { HsiHz, CsiHz, HseHz }[source] : 0;
            }
        }

        /// <summary>The output of a PLL whose divider is at `field` of its DIVR (8.7.12). </summary>
        private ulong PllHz(int pll, int field) {
            var divide = regs[Pllckselr / 4] >> 8 * pll - 4 & 0x3F;
            var dividers = regs[(0x28 + 8 * pll) / 4];
            var locked = (regs[Cr / 4] & 2u << 22 + 2 * pll) != 0;
            var output = (regs[Pllcfgr / 4] >> 13 + 3 * pll + (field == 9 ? 0 : 1) & 1) != 0;
            var vco = divide == 0 || !locked || !output ? 0 : PllInputHz / divide * ((dividers & 0x1FF) + 1);
            return vco / ((dividers >> field & 0x7F) + 1);
        }

        private const long Cr = 0x00, Hsicfgr = 0x04, Csicfgr = 0x0C, Cfgr = 0x10, Pllckselr = 0x28, Pllcfgr = 0x2C;
        private const long LastClock = 0x44, Bdcr = 0x70, Rsr = 0xD0, MpuRasr = 0xDA0;
        private const long FirstReset = 0x7C, LastReset = 0x9C, ToReset = 0x58;
        private const uint HsiOn = 1, HsiReady = 4, DomainsReady = 0xC000, Timpre = 0x8000, FractionsOn = 0x111;
        private const ulong HsiReset = 64000000, CsiHz = 4000000, HseHz = 25000000;
        private static readonly int[] SourceReady = { 2, 8, 17, 25, 31, 31, 31, 31 };

        private readonly uint[] regs = new uint[0x400 / 4];
        private readonly List<(IBusPeripheral Peripheral, uint Enable, int Bit)> gates = new();
        private readonly IBusController bus;
        private readonly Bench bench;
        private readonly CortexM cpu;
        private readonly NVIC nvic;
        private readonly DWT dwt;
        private readonly STM32_Timer timer5;
    }

    public sealed class Pwr : IDoubleWordPeripheral, IKnownSize {
        public Pwr(Bench bench) {
            this.bench = bench;
            Reset();
        }

        public long Size => 0x400;

        public void Reset() {
            // Only a power-on resets CR2 and the supply register CR3 (6.8.3, 6.8.4).
            Array.Clear(regs, 4, regs.Length - 4);
            regs[0] = 0xF000C000u;
            regs[6] = 0x4000u;
        }

        public uint ReadDoubleWord(long offset) {
            Known(offset);
            return offset switch {
                // ACTVOSRDY only comes with a valid supply, written once (6.8.2, 6.8.4). ACTVOS follows VOS.
                0x04 => (regs[6] & 0xC000u) | (supplySet ? 1u << 13 : 0),
                // VOSRDY (6.8.6).
                0x18 => regs[6] | (supplySet ? 1u << 13 : 0),
                _ => regs[offset / 4],
            };
        }

        public void WriteDoubleWord(long offset, uint value) {
            Known(offset);
            if (offset == 0x0C) {
                if (supplySet && (byte)value != (byte)regs[3]) {
                    bench.Breach("RM0468 6.8.4", $"supply 0x{value:X} written a second time");
                    return;
                }
                supplySet = true;
            }
            if (offset == 0x18 && !supplySet) {
                bench.Breach("RM0468 6.8.4", "voltage scale changed before the supply is set");
            }
            regs[offset / 4] = value;
        }

        private void Known(long offset) {
            if (offset % 4 != 0 || offset > 0x28 || offset is 0x14 or 0x1C) {
                bench.Gap($"PWR+0x{offset:X} isn't modelled");
            }
        }

        private bool supplySet;
        private readonly uint[] regs = { 0, 0, 0, 0x46, 0, 0, 0, 0, 0, 0, 0 };
        private readonly Bench bench;
    }
}
