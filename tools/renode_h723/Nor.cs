// The board's NOR, a Puya PY25Q64HA in SPI mode (datasheet V1.6): the commands of table 10-1 that the firmware uses.
using System;
using System.Collections.Generic;
using System.Linq;

using Antmicro.Renode.Core;

namespace Antmicro.Renode.Peripherals.DriveLink {
    /// <summary>One command as the controller clocks it out.</summary>
    public struct Frame {
        public byte Opcode;
        public uint Address, Dummy;
        public int InstructionLines, AddressLines, AddressBytes, DataLines, DataBytes;
        public bool Read, Alternate;
    }

    public sealed class Nor : IPeripheral {
        public Nor(Bench bench) {
            this.bench = bench;
            Array.Fill(cells, (byte)0xFF);
        }

        /// <summary>A reset of the MCU doesn't reach the NOR, which has no reset pin here. An erase goes on.</summary>
        public void Reset() { }

        public void Load(string path, uint offset) => System.IO.File.ReadAllBytes(path).CopyTo(cells, offset);

        public void Save(string path) => System.IO.File.WriteAllBytes(path, cells);

        /// <summary>Runs a command. `data` goes to the NOR, or comes back when the frame reads.</summary>
        public void Transfer(Frame frame, byte[] data) {
            if (frame.Read) {
                Array.Fill(data, (byte)0xFF);
            }
            if (!Shapes.TryGetValue(frame.Opcode, out var shape)) {
                if (Others.Contains(frame.Opcode)) {
                    bench.Gap($"command 0x{frame.Opcode:X2} of the NOR");
                } else {
                    bench.Breach("PY25Q64HA 10.1", $"command 0x{frame.Opcode:X2} doesn't exist");
                }
                return;
            }
            var wrong = Difference(frame, shape);
            if (wrong != null) {
                bench.Breach("PY25Q64HA 10.1", $"command 0x{frame.Opcode:X2} with {wrong}");
                return;
            }
            Finish();
            if ((status & Wip) != 0 && frame.Opcode != 0x05 && frame.Opcode != 0x35) {
                // Only the status can be read during an erase or a program (10.5). Any other command is neglected.
                bench.Note("neglected", $"0x{frame.Opcode:X2}");
                return;
            }
            Run(frame, data);
        }

        private static string Difference(Frame frame, Shape shape) {
            if (frame.InstructionLines != 1 || frame.Alternate) {
                return "another instruction phase than one line";
            }
            if (frame.AddressBytes != shape.AddressBytes || shape.AddressBytes != 0 && frame.AddressLines != 1) {
                return $"{frame.AddressBytes} address bytes on {frame.AddressLines} lines";
            }
            if (frame.Dummy != shape.Dummy) {
                return $"{frame.Dummy} dummy cycles, not {shape.Dummy}";
            }
            if (frame.DataBytes < shape.Least || frame.DataBytes > shape.Most) {
                return $"{frame.DataBytes} data bytes";
            }
            return frame.DataBytes != 0 && (frame.DataLines != shape.Lines || frame.Read != shape.Read)
                ? $"data {(frame.Read ? "read" : "written")} on {frame.DataLines} lines" : null;
        }

        private void Run(Frame frame, byte[] data) {
            switch (frame.Opcode) {
            case 0x05:
                Array.Fill(data, status);
                break;
            case 0x35:
                Array.Fill(data, configuration);
                break;
            case 0x9F:
                new byte[] { 0x85, 0x20, 0x17 }.AsSpan(0, data.Length).CopyTo(data);
                break;
            case 0x06:
                status |= Wel;
                break;
            case 0x04:
                status &= Wel ^ 0xFF;
                break;
            case 0x50:
                // This one clears WEL too, and so does a write of the status (10.3).
                status &= Wel ^ 0xFF;
                volatileWrite = true;
                return;
            case 0x01:
                WriteStatus(data);
                break;
            case 0x03:
            case 0x6B:
                if (frame.Opcode == 0x6B) {
                    NeedQuad("10.15");
                }
                for (var i = 0; i < data.Length; i++) {
                    data[i] = cells[(frame.Address + i) % cells.Length];
                }
                break;
            case 0x20:
                if (Writable("10.26")) {
                    // Any address in the sector selects it.
                    var sector = frame.Address & ~0xFFFu;
                    Array.Fill(cells, (byte)0xFF, (int)sector, 0x1000);
                    StartWrite("nor-erase", sector, EraseUs);
                }
                break;
            case 0x32:
                if (Writable("10.31") && NeedQuad("10.31")) {
                    // Bits only go to 0. The address wraps in its page, and only the last 256 bytes count.
                    for (var i = Math.Max(0, data.Length - 256); i < data.Length; i++) {
                        cells[frame.Address & ~0xFFu | frame.Address + i & 0xFF] &= data[i];
                    }
                    StartWrite("nor-program", frame.Address, ProgramUs);
                }
                break;
            }
            volatileWrite = false;
        }

        private void WriteStatus(byte[] data) {
            // After 50h the bits change at once and in the volatile copy alone (10.4, 10.7).
            if (!volatileWrite) {
                bench.Gap("a non-volatile write of the NOR's status register");
                return;
            }
            status = (byte)(data[0] & 0xFC);
            if (data.Length > 1) {
                configuration = (byte)(data[1] & 0x7B);
            }
        }

        private bool Writable(string section) {
            if ((status & Wel) != 0) {
                return true;
            }
            bench.Breach("PY25Q64HA " + section, "erase or program without a write enable before it");
            return false;
        }

        private bool NeedQuad(string section) {
            if ((configuration & QuadEnable) != 0) {
                return true;
            }
            bench.Breach("PY25Q64HA " + section, "four data lines while QE is 0");
            return false;
        }

        private void StartWrite(string kind, uint address, double us) {
            status |= Wip;
            busyUntil = bench.NowUs + us;
            bench.Operation(kind, address);
        }

        private void Finish() {
            if ((status & Wip) != 0 && bench.NowUs >= busyUntil) {
                status = (byte)(status & ~(Wip | Wel));
            }
        }

        private record struct Shape(int AddressBytes, uint Dummy, int Lines, int Least, int Most, bool Read);

        private static readonly Dictionary<byte, Shape> Shapes = new Dictionary<byte, Shape> {
            [0x01] = new Shape(0, 0, 1, 1, 2, false),
            [0x03] = new Shape(3, 0, 1, 1, Capacity, true),
            [0x04] = new Shape(0, 0, 0, 0, 0, false),
            [0x05] = new Shape(0, 0, 1, 1, Capacity, true),
            [0x06] = new Shape(0, 0, 0, 0, 0, false),
            [0x20] = new Shape(3, 0, 0, 0, 0, false),
            [0x32] = new Shape(3, 0, 4, 1, Capacity, false),
            [0x35] = new Shape(0, 0, 1, 1, Capacity, true),
            [0x50] = new Shape(0, 0, 0, 0, 0, false),
            [0x6B] = new Shape(3, 8, 4, 1, Capacity, true),
            [0x9F] = new Shape(0, 0, 1, 1, 3, true),
        };

        // The rest of table 10-1.
        private static readonly byte[] Others = {
            0x02, 0x0B, 0x0D, 0x11, 0x15, 0x31, 0x36, 0x38, 0x39, 0x3B, 0x3D, 0x42, 0x44, 0x48, 0x4B, 0x52, 0x5A, 0x60,
            0x66, 0x75, 0x77, 0x7A, 0x7E, 0x90, 0x92, 0x94, 0x98, 0x99, 0xAB, 0xB9, 0xBB, 0xBD, 0xC7, 0xD8, 0xE7, 0xEB,
            0xED, 0xFF,
        };

        private const int Capacity = 8 * 1024 * 1024;
        private const byte Wip = 1, Wel = 2, QuadEnable = 2;
        // Typical times (tSE and tPP in chapter 5), so that a write outlives a reset of the MCU.
        private const double EraseUs = 50000, ProgramUs = 500;

        private byte status, configuration;
        private bool volatileWrite;
        private double busyUntil;
        private readonly byte[] cells = new byte[Capacity];
        private readonly Bench bench;
    }
}
