"""Unit tests for tools/compare_code.py, with canned objdump output."""
import contextlib
import io
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import compare_code

ARM, XTENSA = 0x28, 0x5E

HEADERS = '''
x.obj:     file format elf32-littlearm

Sections:
Idx Name          Size      VMA       LMA       File off  Algn
  0 .text         00000000  00000000  00000000  00000034  2**1
                  CONTENTS, ALLOC, LOAD, READONLY, CODE
'''
CODE = '''
Disassembly of section .text:

{f:08x} <_Z1fi>:
{f0:8x}:\tpush\t{{r4, lr}}
{f2:8x}:\tcmp\tr0, #{limit}
{f4:8x}:\tbls.n\t{fa:x} <_Z1fi+0xa>
{f6:8x}:\tbl\t{f:x} <_Z1gi>
\t\t\t{f6:x}: R_ARM_THM_CALL\t{callee}
{fa:8x}:\tpop\t{{r4, pc}}
'''
G = '''
{g:08x} <_Z1gi>:
{g:8x}:\tldr\tr3, [pc, #4]\t@ ({g8:x} <_Z1gi+0x8>)
{g2:8x}:\tb.n\t{g2:x} <_Z1gi+0x2>
{g8:8x}:\t.word\t0x00000000
\t\t\t{g8:x}: R_ARM_ABS32\t.rodata.table
'''


def code(start=0, limit=4, callee='_Z1gi', with_g=True):
    text = CODE.format(f=start, limit=limit, callee=callee, **{f'f{n:x}': start + n for n in (0, 2, 4, 6, 10)})
    g = start + 12
    return text + (G.format(g=g, g2=g + 2, g8=g + 8) if with_g else '')


def symbols(*lines):
    """`objdump -t` of (flags, section, name)."""
    return '\nSYMBOL TABLE:\n' + ''.join(f'00000000 {flags} {where}\t00000004 {name}\n' for flags, where, name in lines) + '\n\n'


def section(index, name, size, flags, align=2):
    return f'  {index} {name:<13} {size:08x}  00000000  00000000  00000040  2**{align}\n                  {flags}\n'


RODATA = section(1, '.rodata.table', 8, 'CONTENTS, ALLOC, LOAD, RELOC, READONLY, DATA')
BSS = section(2, '.bss.state', 16, 'ALLOC')
DEBUG = section(3, '.debug_info', 64, 'CONTENTS, RELOC, READONLY, DEBUGGING, OCTETS')


def table(first='00000000', target='_Z1fi'):
    return ('\nx.obj:     file format elf32-littlearm\n\n'
            'RELOCATION RECORDS FOR [.rodata.table]:\nOFFSET   TYPE              VALUE\n'
            f'00000004 R_ARM_ABS32       {target}\n\n\n'
            f'Contents of section .rodata.table:\n 0000 {first} 00000000                    ........        \n')


class CompareCodeTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.canned = {}  # {path: (output with the code, output with the data)}
        for name in ('before', 'after'):
            (self.root / name).mkdir()

    def add(self, build, code_text, data_text='', headers='', name='src/x.cpp.obj', machine=ARM):
        path = self.root / build / name
        path.parent.mkdir(parents=True, exist_ok=True)
        # The path makes the two files differ, as debug information does.
        path.write_bytes(b'\x7fELF' + bytes(14) + machine.to_bytes(2, 'little') + str(path).encode())
        self.canned[str(path)] = (HEADERS + headers + code_text, data_text)

    def run_tool(self, *options):
        def run(argv):
            text = self.canned[str(argv[-1])]
            if '-d' in argv:
                return text[0]
            self.dumped = [argv[index + 1] for index, arg in enumerate(argv) if arg == '-j']
            return text[1]

        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(compare_code, 'run', side_effect=run), \
                mock.patch.object(compare_code, 'demangled', side_effect=lambda names, tool: {n: n for n in names}), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            result = compare_code.main([str(self.root / 'before'), str(self.root / 'after'),
                                        '--objdump', 'objdump', *options])
        return result, out.getvalue(), err.getvalue()

    def test_equal_code_at_other_addresses_is_equal(self):
        self.add('before', code(), table(), RODATA + BSS + DEBUG)
        self.add('after', code(start=0x100), table(), RODATA + BSS + DEBUG)
        result, out, _ = self.run_tool()
        self.assertEqual((result, out), (0, '1 object files, 0 of them byte for byte the same: the code is equal\n'))
        self.assertEqual(self.dumped, ['.rodata.table'])  # no debug information

    def test_changed_instruction_names_only_its_function(self):
        self.add('before', code())
        self.add('after', code(limit=5))
        result, out, _ = self.run_tool()
        self.assertEqual(result, 1)
        self.assertIn('differs src/x.cpp.obj: function _Z1fi\n', out)
        self.assertNotIn('_Z1gi', out)

    def test_changed_call_target_differs(self):
        self.add('before', code())
        self.add('after', code(callee='_Z1hi'))
        result, out, _ = self.run_tool('--diff', '_Z1f')
        self.assertEqual(result, 1)
        self.assertIn('-6: R_ARM_THM_CALL _Z1gi', out)
        self.assertIn('+6: R_ARM_THM_CALL _Z1hi', out)

    def test_changed_data_differs(self):
        self.add('before', code(), table(), RODATA)
        for changed in (table(first='01000000'), table(target='_Z1gi')):
            with self.subTest(changed):
                self.add('after', code(), changed, RODATA)
                result, out, _ = self.run_tool()
                self.assertEqual(result, 1)
                self.assertIn('differs src/x.cpp.obj: section .rodata.table\n', out)

    def test_changed_size_of_zeroed_data_differs(self):
        self.add('before', code(), headers=BSS)
        self.add('after', code(), headers=BSS.replace('00000010', '00000020'))
        result, out, _ = self.run_tool('--diff', '.bss')
        self.assertEqual(result, 1)
        self.assertIn('-16 bytes\n+32 bytes', out)

    def test_changed_alignment_differs(self):
        code_section = section(4, '.text', 32, 'CONTENTS, ALLOC, LOAD, READONLY, CODE', align=1)
        for old, name in ((RODATA, '.rodata.table'), (BSS, '.bss.state'), (code_section, '_Z1fi')):
            with self.subTest(name):
                self.add('before', code(with_g=False), table() if old is RODATA else '', old)
                self.add('after', code(with_g=False), table() if old is RODATA else '', re.sub(r'2\*\*\d', '2**5', old))
                result, out, _ = self.run_tool()
                self.assertEqual((result, len(out.splitlines())), (1, 2))
                self.assertIn(f'{name}\n', out)
                self.assertIn('+aligned to 2**5', self.run_tool('--diff', name)[1])

    def test_changed_symbol_differs(self):
        handler = ('g     F', '.text', 'handler')
        for old, new, state in ((handler, ('  w   F', '.text', 'handler'), 'differs'),
                                (handler, ('g     F', '.text', '.hidden handler'), 'differs'),
                                (handler, ('l     F', '.text', 'handler'), 'gone   '),
                                (('l     F', '.text', 'alias'), ('g     F', '.text', 'alias'), 'new    '),
                                (('       ', '*UND*', 'x'), ('  w    ', '*UND*', 'x'), 'new    ')):
            with self.subTest(new=new):
                self.add('before', symbols(old) + code())
                self.add('after', symbols(new) + code())
                result, out, _ = self.run_tool()
                self.assertEqual(result, 1)
                self.assertRegex(out, rf'^{state} src/x.cpp.obj: symbol (handler|alias|x)\n1 object')

    def test_a_new_function_is_named_once(self):
        both = (('g     F', '.text', '_Z1fi'), ('g     F', '.text', '_Z1gi'))
        self.add('before', symbols(both[0]) + code(with_g=False))
        self.add('after', symbols(*both) + code())
        result, out, _ = self.run_tool()
        self.assertEqual((result, out.splitlines()[:-1]), (1, ['new     src/x.cpp.obj: function _Z1gi']))

    def test_identical_files_are_counted(self):
        for name in ('before', 'after'):
            self.add(name, code())
            (self.root / name / 'src/x.cpp.obj').write_bytes(b'\x7fELF' + bytes(14) + ARM.to_bytes(2, 'little'))
        self.assertEqual(self.run_tool()[:2], (0, '1 object files, 1 of them byte for byte the same: the code is equal\n'))

    def test_new_and_missing_functions_and_files(self):
        self.add('before', code())
        self.add('after', code(with_g=False))
        self.add('after', code(), name='src/y.cpp.obj')
        result, out, _ = self.run_tool()
        self.assertEqual(result, 1)
        self.assertIn('gone    src/x.cpp.obj: function _Z1gi\n', out)
        self.assertIn('new     src/y.cpp.obj: the object file\n', out)
        self.assertIn('2 object files, 0 of them byte for byte the same: 0 functions, sections or symbols differ, 1 new, 1 gone', out)

    def test_xtensa_literals_are_compared_as_data(self):
        headers = section(1, '.literal._Z1fi', 4, 'CONTENTS, ALLOC, LOAD, RELOC, READONLY, CODE')
        text = '\nDisassembly of section .literal._Z1fi:\n\n00000000 <.literal._Z1fi>:\n   0:\t.byte\t00\n' \
               '\t\t\t0: R_XTENSA_32\tstate\n' \
               '\nDisassembly of section .text._Z1fi:\n\n00000000 <_Z1fi>:\n   0:\tentry\ta1, 32\n' \
               '   3:\tl32r\ta2, fffc0004 <_Z1fi+0xfffc0004>\n\t\t\t3: R_XTENSA_SLOT0_OP\t.literal._Z1fi\n'
        data = '\nRELOCATION RECORDS FOR [.literal._Z1fi]:\nOFFSET   TYPE              VALUE\n' \
               '00000000 R_XTENSA_32       {}\n\n\nContents of section .literal._Z1fi:\n 0000 00000000     ....  \n'
        self.add('before', text, data.format('state'), headers, machine=XTENSA)
        self.add('after', text, data.format('state+0x00000004'), headers, machine=XTENSA)
        result, out, _ = self.run_tool()
        self.assertEqual(result, 1)
        self.assertEqual(out.splitlines()[0], 'differs src/x.cpp.obj: section .literal._Z1fi')
        self.assertEqual(len(out.splitlines()), 2)

    def test_unreadable_object_file_is_an_error(self):
        self.add('before', code())
        self.add('after', code())
        path = self.root / 'after/src/x.cpp.obj'
        path.write_bytes(b'')
        self.assertEqual(self.run_tool()[0], 2)
        path.write_bytes(b'\x7fELF' + bytes(14) + ARM.to_bytes(2, 'little'))
        out, err = io.StringIO(), io.StringIO()
        failed = mock.Mock(returncode=1, stdout='', stderr='objdump: file truncated\n')
        with mock.patch.object(compare_code.subprocess, 'run', return_value=failed), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            result = compare_code.main([str(self.root / 'before'), str(self.root / 'after'), '--objdump', 'objdump'])
        self.assertEqual((result, out.getvalue()), (2, ''))
        self.assertIn('file truncated', err.getvalue())

    def test_output_of_another_objdump_is_an_error(self):
        # llvm-objdump has no load address in its section table and pads its addresses.
        table_of_llvm = HEADERS.replace('00000000  00000000  00000000  00000034  2**1', '00000000 00000000 TEXT')
        for headers, text in ((table_of_llvm, code()), (HEADERS, code().replace(':\t', ':      \t'))):
            with self.subTest(headers=headers), mock.patch(f'{__name__}.HEADERS', headers):
                self.add('before', text)
                self.add('after', text)
                result, out, err = self.run_tool()
                self.assertEqual((result, out), (2, ''))
                self.assertIn('does not print what GNU objdump does', err)

    def test_folder_without_object_files_is_an_error(self):
        self.add('before', code())
        result, out, err = self.run_tool()
        self.assertEqual((result, out), (2, ''))
        self.assertIn('no object files', err)

    def test_skip_leaves_out_a_tool_of_the_pc(self):
        self.add('before', code())
        self.add('after', code())
        self.add('after', code(), name='pioasm/main.cpp.o')
        self.assertEqual(self.run_tool()[0], 1)
        self.assertEqual(self.run_tool('--skip', 'pioasm/*')[0], 0)

    def test_diff_without_a_match_is_an_error(self):
        self.add('before', code())
        self.add('after', code(limit=5))
        self.assertEqual(self.run_tool('--diff', 'nothing')[0], 2)

    def test_the_objdump_follows_the_machine(self):
        with mock.patch.object(compare_code.workspace, 'require', return_value=Path('/arm/bin')), \
                mock.patch.object(compare_code.toolchains, 'idf_env', return_value={'PATH': '/idf'}), \
                mock.patch.object(compare_code.shutil, 'which', side_effect=lambda name, path: f'{Path(path).as_posix()}/{name}'):
            self.addCleanup(compare_code.objdump_for.cache_clear)
            self.assertEqual(compare_code.objdump_for(ARM), '/arm/bin/arm-none-eabi-objdump')
            self.assertEqual(compare_code.objdump_for(XTENSA), '/idf/xtensa-esp32s3-elf-objdump')
            with self.assertRaises(compare_code.CompareError):
                compare_code.objdump_for(0x03)

    def test_long_section_lists_are_split(self):
        names = [f'.rodata.{index:04}{"x" * 90}' for index in range(500)]
        groups = list(compare_code.chunks(names))
        self.assertGreater(len(groups), 1)
        self.assertEqual([name for group in groups for name in group], names)


if __name__ == '__main__':
    unittest.main()
