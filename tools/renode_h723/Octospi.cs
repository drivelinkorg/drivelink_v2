// OCTOSPI1 in indirect mode (RM0468 chapter 25) and its I/O manager (chapter 26).
using System;
using System.Collections.Generic;

using Antmicro.Renode.Core;
using Antmicro.Renode.Peripherals.Bus;

namespace Antmicro.Renode.Peripherals.DriveLink {
    public sealed class Octospi : IDoubleWordPeripheral, IBytePeripheral, IKnownSize {
        public Octospi(Bench bench, Nor nor, Octospim pins) {
            this.bench = bench;
            this.nor = nor;
            this.pins = pins;
            pins.Controller = this;
        }

        public long Size => 0x400;

        public bool Enabled => (regs[0] & 1) != 0;

        public void Reset() {
            Array.Clear(regs);
            Stop();
            flags = 0;
        }

        public uint ReadDoubleWord(long offset) {
            switch (offset) {
            case Sr:
                return flags | (Busy ? 1u << 5 : 0) | (uint)Level << 8;
            case Dr:
                return (uint)(ReadByte(Dr) | ReadByte(Dr) << 8 | ReadByte(Dr) << 16 | ReadByte(Dr) << 24);
            default:
                if (Modelled(offset) == 0) {
                    bench.Gap($"read of OCTOSPI+0x{offset:X}");
                }
                return regs[offset / 4];
            }
        }

        public byte ReadByte(long offset) {
            if (offset != Dr) {
                bench.Gap($"byte read of OCTOSPI+0x{offset:X}");
                return 0;
            }
            if (input == null || taken == input.Length) {
                bench.Breach("RM0468 25.4.8", "data register read with nothing in the FIFO");
                return 0;
            }
            var value = input[taken++];
            Progress();
            return value;
        }

        public void WriteByte(long offset, byte value) {
            if (offset != Dr) {
                bench.Gap($"byte write of OCTOSPI+0x{offset:X}");
                return;
            }
            // The first byte starts a write with data (25.4.8).
            if (!Enabled || Mode != 0 || DataMode == 0 || !ready) {
                bench.Breach("RM0468 25.4.8", "data register written without a write command");
                return;
            }
            output.Add(value);
            if (output.Count == regs[Dlr / 4] + 1) {
                var data = output.ToArray();
                Stop();
                Run(data, false);
                flags |= Tcf;
            }
        }

        public void WriteDoubleWord(long offset, uint value) {
            if (offset == Dr) {
                // Bytes beyond the length of the command are dropped (25.4.8).
                for (var i = 0; i < 4 && (i == 0 || ready); i++) {
                    WriteByte(Dr, (byte)(value >> 8 * i));
                }
                return;
            }
            if ((value & ~Modelled(offset)) != 0) {
                bench.Gap($"OCTOSPI+0x{offset:X} = 0x{value:X8}");
            }
            if (offset == Fcr) {
                flags &= ~value;
                return;
            }
            // ABORT and EN always work, all else is refused during a transfer (25.7.1, 25.7.8 to 25.7.17).
            if (offset == 0 && ((value & 2) != 0 || (value & 1) == 0)) {
                Stop();
                value &= ~2u;
            }
            if (Busy) {
                bench.Breach("RM0468 25.4.14", $"OCTOSPI+0x{offset:X} written during a transfer");
                return;
            }
            regs[offset / 4] = value;
            if (offset == Ir || offset == Ar && AddressMode != 0) {
                ready = offset == Ar || AddressMode == 0;
                Trigger();
            }
        }

        private void Trigger() {
            var length = DataMode == 0 ? 0 : (long)regs[Dlr / 4] + 1;
            if (!ready || !Enabled) {
                if (!Enabled) {
                    bench.Breach("RM0468 25.7.1", "command while OCTOSPI is disabled");
                }
                return;
            }
            if (Mode > 1) {
                bench.Gap("status polling and memory-mapped mode");
                return;
            }
            // An address, or an address and a length, beyond the device sets TEF (25.4.16).
            if (AddressMode != 0 && regs[Ar / 4] + length > 2L << (int)(regs[Dcr1 / 4] >> 16 & 0x1F)) {
                bench.Breach("RM0468 25.4.16", $"address 0x{regs[Ar / 4]:X} and {length} bytes beyond the device");
                flags |= 1;
                return;
            }
            if (Mode == 0 && length != 0) {
                return;
            }
            var data = new byte[length];
            Run(data, Mode == 1);
            if (length != 0) {
                input = data;
                taken = 0;
                Progress();
                return;
            }
            Stop();
            flags |= Tcf;
        }

        private void Run(byte[] data, bool read) {
            // Without its port and pins the command never gets to the NOR (26.4.2).
            if (!pins.Connected) {
                bench.Breach("RM0468 26.4.2", "command while OCTOSPI1 isn't connected to port 1");
                return;
            }
            var format = regs[Ccr / 4];
            if ((format & (1u << 3 | 3u << 4 | 1u << 11 | 1u << 27 | 1u << 29 | 1u << 31)) != 0) {
                bench.Gap("double rate, DQS, SIOO and instructions of more than a byte");
            }
            nor.Transfer(new Frame {
                Opcode = (byte)regs[Ir / 4],
                InstructionLines = Lines(format),
                AddressLines = Lines(format >> 8),
                AddressBytes = AddressMode == 0 ? 0 : (int)(format >> 12 & 3) + 1,
                Address = regs[Ar / 4],
                Alternate = (format >> 16 & 7) != 0,
                Dummy = regs[Tcr / 4] & 0x1F,
                DataLines = Lines(format >> 24),
                DataBytes = data.Length,
                Read = read,
            }, data);
        }

        private void Progress() {
            // The FIFO holds 32 bytes. TCF comes with the last byte from the NOR, BUSY goes with the last one read.
            if (input.Length - taken <= FifoSize) {
                flags |= Tcf;
            }
            if (taken == input.Length) {
                Stop();
            }
        }

        private void Stop() {
            input = null;
            output.Clear();
            ready = false;
        }

        /// <summary>The bits of a register that do something here. Any other one is a gap.</summary>
        private static uint Modelled(long offset) => offset switch {
            0 => 0x30000003,        // FMODE, ABORT, EN
            Dcr1 => 0x001F3F09,     // DEVSIZE, CSHT, DLYBYP, CKMODE
            0x0C => 0xFF,           // PRESCALER
            Tcr => 0x1F,            // DCYC
            Fcr or Dlr or Ar or Ccr or Ir => uint.MaxValue,
            _ => 0,
        };

        private static int Lines(uint field) => (field & 7) == 0 ? 0 : 1 << (int)(field & 7) - 1;

        private bool Busy => input != null || output.Count != 0;

        private int Level => input != null ? Math.Min(FifoSize, input.Length - taken) : 0;

        private uint Mode => regs[0] >> 28 & 3;

        private uint AddressMode => regs[Ccr / 4] >> 8 & 7;

        private uint DataMode => regs[Ccr / 4] >> 24 & 7;

        private const long Dcr1 = 0x08, Sr = 0x20, Fcr = 0x24, Dlr = 0x40, Ar = 0x48, Dr = 0x50;
        private const long Ccr = 0x100, Tcr = 0x108, Ir = 0x110;
        private const uint Tcf = 2;
        private const int FifoSize = 32;

        private uint flags;
        private bool ready;
        private byte[] input;
        private int taken;
        private readonly List<byte> output = new List<byte>();
        private readonly uint[] regs = new uint[0x400 / 4];
        private readonly Bench bench;
        private readonly Nor nor;
        private readonly Octospim pins;
    }

    /// <summary>The I/O manager. The NOR is on port 1, with IO0 to IO3 on its low half.</summary>
    public sealed class Octospim : IDoubleWordPeripheral, IKnownSize {
        public Octospim(Bench bench) {
            this.bench = bench;
            Reset();
        }

        public long Size => 0x400;

        public Octospi Controller { get; set; }

        /// <summary>Clock, NCS and IO[3:0] of port 1 on, from OCTOSPI1 (26.5.2) and not multiplexed (26.5.1).</summary>
        public bool Connected => (regs[1] & 0x00070303) == 0x00010101 && (regs[0] & 1) == 0;

        public void Reset() {
            Array.Clear(regs);
            regs[1] = 0x03010111;
            regs[2] = 0x07050333;
        }

        public uint ReadDoubleWord(long offset) {
            return offset <= 8 ? regs[offset / 4] : 0;
        }

        public void WriteDoubleWord(long offset, uint value) {
            if (offset > 8) {
                bench.Gap($"OCTOSPIM+0x{offset:X} isn't modelled");
                return;
            }
            if (Controller.Enabled) {
                bench.Breach("RM0468 26.4.2", "port set up while OCTOSPI1 is enabled");
            }
            regs[offset / 4] = value;
        }

        private readonly uint[] regs = new uint[3];
        private readonly Bench bench;
    }
}
