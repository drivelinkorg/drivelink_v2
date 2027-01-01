"""aux_smoke.py's run on the real bus.spi, with the aux board that vdev has on every chip select of a main
(host/vdev/README.md, Simulated SPI auxes). The HIL suite runs it with either board profile."""
from aux_bus_bench import SPI
from aux_hil_bench import AUX_LAYOUTS
import aux_smoke
from bench.inventory import S3_AUX

AUX_OF = {'esp32s3': S3_AUX, 'h723': 'f411'}  # the aux that vdev gives a main (simulation/D-63)


class SpiBus:
    """bus.spi on the pins of `board` by role, with an aux on its first chip select."""
    type = SPI

    def __init__(self, board, pins, scenario):
        layout = AUX_LAYOUTS[AUX_OF[board.kind]]
        self.motor, self.encoder, self.servo = layout['motor'], layout['encoder'], layout['servo']
        lines = {name: pins[f'aux_{name}'] for name in ('sclk', 'mosi', 'miso', 'cs0')}
        self.params = {**lines, 'unit': board.module_units('bus.spi', lines)['unit']}
        self.scenario = scenario

    def unplug(self, _bus):
        self.scenario(f'spi-unplug {self.params["unit"]} 0')

    def replug(self, _bus):
        self.scenario(f'spi-replug {self.params["unit"]} 0')


def run(cli_path, endpoint, board, pins, scenario):
    """`pins` by role, as in the inventory. `scenario(action)` sends an action to the vdev."""
    aux_smoke.run(cli_path, endpoint, bus_of=lambda _cli: SpiBus(board, pins, scenario))
