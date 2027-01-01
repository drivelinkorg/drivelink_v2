// What every model of the emulated H723 board shares: the trace that tools/renode_h723.py reads, the
// report of a broken rule, the cut at a chosen erase or program, and the cause of a reset.
// Manual here and in the other files: ST RM0468 Rev 3. NOR: Puya PY25Q64HA V1.6.
using System;
using System.IO;

using Antmicro.Renode.Core;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.CPU;

namespace Antmicro.Renode.Peripherals.DriveLink {
    public enum ResetCause { PowerOn, Pin, Software, Watchdog }

    /// <summary>GPIO input 0 is the user LED (PE3).</summary>
    public sealed class Bench : IPeripheral, IGPIOReceiver {
        public Bench(IMachine machine) {
            this.machine = machine;
        }

        public void Reset() { }

        /// <summary>One line for each event: the emulated time in us, its kind and its text.</summary>
        public void TraceTo(string path) {
            trace = new StreamWriter(path) { AutoFlush = true };
        }

        public void Note(string kind, string text) {
            lock (writing) {
                trace?.WriteLine($"{(ulong)NowUs} {kind} {text}");
            }
        }

        /// <summary>The firmware broke a rule of the manual or the datasheet, in `section`.</summary>
        public void Breach(string section, string text) {
            var pc = machine.SystemBus.TryGetCurrentCPU(out var cpu) ? $" (pc 0x{cpu.PC.RawValue:X8})" : "";
            Note("breach", $"{section}: {text}{pc}");
            // Also in Renode's log, whose own messages have no emulated time: so that the runner knows which came first.
            this.Log(LogLevel.Error, "breach");
        }

        /// <summary>The firmware uses something the models don't have. The run proves nothing then.</summary>
        public void Gap(string text) => Note("gap", text);

        public double NowUs {
            get {
                if (machine.SystemBus.TryGetCurrentCPU(out var cpu)) {
                    cpu.SyncTime();
                }
                return machine.ElapsedVirtualTime.TimeElapsed.TotalMicroseconds;
            }
        }

        public void OnGPIO(int number, bool value) {
            if (value != led) {
                led = value;
                Note("led", value ? "1" : "0");
            }
        }

        /// <summary>Resets the MCU by its pin at the n-th coming `operation` in [from, to).</summary>
        public void CutAt(string operation, uint from, uint to, uint nth) {
            cut = (operation, from, to, nth);
        }

        /// <summary>Every erase and program comes by here. True: the reset comes at this one.</summary>
        public bool Operation(string kind, uint address) {
            if (cut.Kind != kind || address < cut.From || address >= cut.To || --cut.Left != 0) {
                return false;
            }
            cut = default;
            Note("cut", $"{kind} 0x{address:X8}");
            PinReset();
            return true;
        }

        public void PinReset() => RequestReset(ResetCause.Pin);

        public void RequestReset(ResetCause cause) {
            pending = cause;
            machine.RequestReset();
        }

        /// <summary>The cause of the reset that runs now. Only IWDG1 resets the machine on its own.</summary>
        public ResetCause TakeCause() {
            var cause = NowUs == 0 ? ResetCause.PowerOn : pending ?? ResetCause.Watchdog;
            pending = null;
            Note("reset", cause.ToString());
            return cause;
        }

        private StreamWriter trace;
        private ResetCause? pending;
        private bool led;
        private (string Kind, uint From, uint To, uint Left) cut;
        private readonly IMachine machine;
        private readonly object writing = new object();
    }
}
