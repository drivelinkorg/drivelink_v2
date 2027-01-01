// A USART in FIFO mode with the receiver timeout (RM0468 chapter 53). What it sends leaves at once.
// What it receives comes at the line's speed, in groups of a half FIFO.
using System;
using System.Collections.Generic;

using Antmicro.Renode.Core;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Peripherals.Timers;
using Antmicro.Renode.Peripherals.UART;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.DriveLink {
    public sealed class Usart : IDoubleWordPeripheral, IKnownSize, IUARTWithBufferState {
        public Usart(IMachine machine, Bench bench, Rcc rcc) {
            this.bench = bench;
            this.rcc = rcc;
            IRQ = new GPIO();
            line = new LimitTimer(machine.ClockSource, 1, this, "line", 1, workMode: WorkMode.OneShot);
            line.EventEnabled = true;
            line.LimitReached += LineEvent;
        }

        public long Size => 0x400;

        public GPIO IRQ { get; }

        public event Action<byte> CharReceived;

        public event Action<BufferState> BufferStateChanged { add { } remove { } }

        public BufferState BufferState => BufferState.Ready;

        public Bits StopBits => Bits.One;

        public Parity ParityBit => Parity.None;

        /// <summary>The kernel clock over the prescaler and BRR, with 16 samples (53.5.8).</summary>
        public uint BaudRate => (uint)(rcc.Usart3Hz / Prescalers[regs[Presc] & 0xF] / Math.Max(regs[Brr], 1));

        public void Reset() {
            Array.Clear(regs);
            arriving.Clear();
            fifo.Clear();
            flags = 0;
            line.Enabled = false;
            IRQ.Unset();
        }

        /// <summary>A byte from the host's end of the line.</summary>
        public void WriteChar(byte value) {
            if ((regs[Cr1] & (Ue | Re)) != (Ue | Re)) {
                // Nobody listens (53.5.6): during a reset the bytes of the host are lost, as on the board.
                return;
            }
            arriving.Enqueue(value);
            if (arriving.Count == 1 || !receiving) {
                StartLine();
            }
        }

        public uint ReadDoubleWord(long offset) {
            switch (offset) {
            case 0x1C:
                return Status;
            case 0x24:
                fifo.TryDequeue(out var value);
                Update();
                return value;
            default:
                if (Modelled(offset) == 0) {
                    bench.Gap($"read of USART+0x{offset:X}");
                }
                return regs[offset / 4];
            }
        }

        public void WriteDoubleWord(long offset, uint value) {
            if ((value & ~Modelled(offset)) != 0) {
                bench.Gap($"USART+0x{offset:X} = 0x{value:X8}");
            }
            switch (offset) {
            case 0x18:
                if ((value & 8) != 0) {
                    fifo.Clear();
                }
                break;
            case 0x20:
                flags &= ~value;
                break;
            case 0x28:
                if ((regs[Cr1] & (Ue | Te)) != (Ue | Te)) {
                    bench.Breach("RM0468 53.5.5", "transmit register written while the transmitter is off");
                    return;
                }
                CharReceived?.Invoke((byte)value);
                break;
            default:
                WriteSetting(offset / 4, value);
                break;
            }
            Update();
        }

        private void WriteSetting(long index, uint value) {
            // These only change while UE is 0 (53.8.2, 53.8.4, 53.8.5, 53.8.14).
            var fixedBits = index switch {
                Cr1 => Fifoen,
                Brr or Presc => uint.MaxValue,
                _ => 0u,
            };
            var stays = (regs[Cr1] & Ue) != 0 && (index != Cr1 || (value & Ue) != 0);
            if (stays && ((regs[index] ^ value) & fixedBits) != 0) {
                bench.Breach("RM0468 53.8", $"USART+0x{index * 4:X} = 0x{value:X8} while the USART is on");
            }
            var on = index == Cr1 && (value & ~regs[Cr1] & Ue) != 0;
            regs[index] = value;
            if (on) {
                bench.Note("uart", $"{BaudRate}");
                if ((value & Fifoen) == 0 || BaudRate == 0) {
                    bench.Gap("a USART without its FIFO or its clock");
                }
            }
            if (index == Cr1 && (value & Ue) == 0) {
                arriving.Clear();
                fifo.Clear();
                flags = 0;
            }
        }

        private void StartLine() {
            receiving = arriving.Count != 0;
            var characters = Math.Min(arriving.Count, FifoSize / 2);
            // 10 bits for a character, or the receiver timeout after the last one (53.5.16).
            var bits = receiving ? 10u * (uint)characters : (regs[Cr2] & Rtoen) != 0 ? regs[Rtor] & 0xFFFFFF : 0;
            line.Enabled = false;
            if (bits == 0 || BaudRate == 0) {
                return;
            }
            group = characters;
            line.Frequency = BaudRate;
            line.Limit = bits;
            line.ResetValue();
            line.Enabled = true;
        }

        private void LineEvent() {
            if (!receiving) {
                flags |= Rtof;
                Update();
                return;
            }
            for (; group > 0 && arriving.Count > 0; group--) {
                var value = arriving.Dequeue();
                if (fifo.Count > FifoSize) {
                    // The FIFO and the data register are full: the character is lost (53.5.6).
                    flags |= Ore;
                    continue;
                }
                fifo.Enqueue(value);
            }
            StartLine();
            Update();
        }

        private void Update() {
            var status = Status;
            var control = regs[Cr1];
            var extra = regs[Cr3];
            // Table 424: each flag with its enable bit.
            IRQ.Set((control & Ue) != 0 && (
                (status & control & (Rxfne | Tc | Txfnf)) != 0
                || (status & Ore) != 0 && ((control & Rxfne) != 0 || (extra & 1) != 0)
                || (status & Rtof) != 0 && (control & 1u << 26) != 0
                || (status & Rxft) != 0 && (extra & 1u << 28) != 0
                || (status & Txft) != 0 && (extra & 1u << 23) != 0));
        }

        /// <summary>The bits of a register that do something here. Any other one is a gap.</summary>
        private static uint Modelled(long offset) => offset switch {
            0x00 => 0x240000ED,     // FIFOEN, RTOIE, TXFNFIE, TCIE, RXFNEIE, TE, RE, UE
            0x04 => Rtoen,
            0x08 => 0xFE800001,     // TXFTCFG, RXFTIE, RXFTCFG, TXFTIE, EIE
            0x0C => 0xFFFF,
            0x14 => 0xFFFFFF,       // RTO
            0x18 => 0x18,           // TXFRQ, RXFRQ
            0x20 => uint.MaxValue,
            0x28 => 0x1FF,
            0x2C => 0xF,
            _ => 0,
        };

        private uint Status => flags | Tc | Txfnf | Txfe | Txft
            | (fifo.Count != 0 ? Rxfne : 0) | (fifo.Count > FifoSize ? Rxff : 0) | (fifo.Count >= Threshold ? Rxft : 0)
            | (regs[Cr1] & Te) << 18 | (regs[Cr1] & Re) << 20;

        /// <summary>RXFTCFG in eighths of the FIFO: 1, 2, 4, 6, 7 and 8 (53.8.4).</summary>
        private int Threshold => new[] { 1, 2, 4, 6, 7, 8, 8, 8 }[regs[Cr3] >> 25 & 7] * FifoSize / 8;

        private const int Cr1 = 0, Cr2 = 1, Cr3 = 2, Brr = 3, Rtor = 5, Presc = 11, FifoSize = 16;
        private const uint Ue = 1, Re = 1u << 2, Te = 1u << 3, Fifoen = 1u << 29, Rtoen = 1u << 23;
        private const uint Ore = 1u << 3, Rxfne = 1u << 5, Tc = 1u << 6, Txfnf = 1u << 7, Rtof = 1u << 11;
        private const uint Txfe = 1u << 23, Rxff = 1u << 24, Rxft = 1u << 26, Txft = 1u << 27;
        private static readonly uint[] Prescalers = { 1, 2, 4, 6, 8, 10, 12, 16, 32, 64, 128, 256, 256, 256, 256, 256 };

        private uint flags;
        private bool receiving;
        private int group;
        private readonly LimitTimer line;
        private readonly uint[] regs = new uint[0x400 / 4];
        private readonly Queue<byte> arriving = new Queue<byte>();
        private readonly Queue<byte> fifo = new Queue<byte>();
        private readonly Bench bench;
        private readonly Rcc rcc;
    }
}
