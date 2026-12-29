"""The pins that vdev runs the bare cases on, against the example inventory and the rules of each case."""
import unittest

from bench import h723_pins
from bench.boards import ADAPTERS
from bench.documented import EXAMPLE, documented_inventory
from bench.inventory import load_inventory

BUS_ROLES = {'aux_sclk', 'aux_mosi', 'aux_miso', 'aux_cs0', 'aux_sda', 'aux_scl', 'aux_boot0', 'aux_nrst'}


class DocumentedTest(unittest.TestCase):
    def test_every_board_has_the_bare_roles_on_free_pins(self):
        for kind, board in ADAPTERS.items():
            with self.subTest(kind):
                inventory = documented_inventory(kind)
                roles = inventory.harness.roles
                self.assertLessEqual({'pwm', 'dir', 'servo', 'enc_a', 'enc_b'} | BUS_ROLES, set(roles))
                self.assertEqual(len(set(roles.values())), len(roles))
                self.assertEqual(inventory.unattended_pin_reasons(roles), [])
                self.assertEqual((inventory.main.kind, inventory.path), (kind, EXAMPLE))
                self.assertFalse(set(inventory.harness.unconnected) & set(board.vdev_uart_pins))

    def test_the_roles_are_those_of_the_example(self):
        declared = load_inventory(EXAMPLE).harness
        roles = documented_inventory('esp32s3').harness.roles
        self.assertEqual(roles | declared.roles, roles)
        self.assertEqual({roles['enc_a'], roles['enc_b']} - set(declared.unconnected), set())

    def test_the_pools_have_the_pins_that_the_pool_cases_need(self):
        inventory, board = documented_inventory('esp32s3'), ADAPTERS['esp32s3']
        self.assertEqual(inventory.pool_pins(board.pools['mcpwm']), board.pools['mcpwm'])
        inventory, board = documented_inventory('h723'), ADAPTERS['h723']
        self.assertEqual(set(board.pools['gpio']) - set(inventory.pool_pins(board.pools['gpio'])),
                         {h723_pins.code('PD8'), h723_pins.code('PD9')})
