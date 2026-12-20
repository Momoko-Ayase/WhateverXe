#!/usr/bin/env python3
"""Execute the production CSB12 wrapper on captured TGL CSB sequences.

The intake state, IO, classification and handler selection are production code.
Native handlers are bank models of the exact TGL donor; the fixture does not
execute the donor, GPU, forcewake or kernel interrupt scheduling.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root/'WhateverXe/kern_xe.cpp').read_text()
header = (root/'WhateverXe/kern_tgl_csb.hpp').read_text()


def block(start):
    a = source.index(start)
    b = source.index('{', a)+1
    depth = 1
    while depth:
        depth += (source[b] == '{')-(source[b] == '}')
        b += 1
    return source[a:b]


def between(start, end):
    a = source.index(start)
    return source[a:source.index(end, a)]


entry = '\n'.join([
    'namespace {',
    between('using TGLCSBMethod =', 'mach_vm_address_t xelpRegularForceWakeOriginal'),
    block('void tglHostBanks(uint8_t *streamer,uint64_t *q)'),
    between('bool tglCSB12Enabled {false};', 'bool tglCSBModeSerialize('),
    '}',
    block('void XE::wrapTGLCSBProcess(void *streamer,uint32_t flags)'),
])
same_context = '\t\t} else if (!event.detail) event.kind = Kind::ElementComplete;\n'
second_item = 'if (active>1 || !*reinterpret_cast<void **>(io.streamer+0x38+active*16)) {'
semaphore = ' return false; // Native dependency retention is disabled; do not lose work.'
aliased = '} else if (runningContext!=nextContext) {'
unverified = '   if (!runningContext || !nextContext) {'
aliased_entry = 'const bool sameSubmission = event.away == event.to && !event.aliased;'
reserved = '\tif (event.kind != Kind::LiteRestore || sameContext || event.detail > 5)\n'
reserved_body = (reserved + '\t\treturn event;\n\tevent.aliased = true;\n'
    '\tif (!event.detail) event.kind = Kind::NewQueueComplete;\n'
    '\telse if (event.detail <= 4) event.kind = Kind::NewQueueWait;\n'
    '\telse event.kind = Kind::NewQueuePreempt;\n')
ready = '      __atomic_store_n(&q[9],1ULL,__ATOMIC_RELEASE);'
ready_check = '  if (!__atomic_load_n(&r.q[9],__ATOMIC_ACQUIRE)) continue;'
engine_scope = '   } else if (runningContext!=nextContext) {'
mutations = {
    # The pre-fix classifier left same-context element switches invalid.
    'same_context_invalid': ('header', same_context,
        '\t\t} else if (event.away == event.to) {\n\t\t} else if (!event.detail) event.kind = Kind::ElementComplete;\n'),
    # Same-context switch without a new queue is not PRM7 lite restore.
    'same_context_lite_restore': ('header', same_context,
        '\t\t} else if (event.away == event.to) event.kind = Kind::LiteRestore;\n' + same_context.replace('\t\t} else if', '\t\telse if')),
    'omit_second_item_guard': ('source', second_item, 'if (false) {'),
    'dispatch_unretained_wait': ('source', semaphore, ' {}'),
    # The 2026-12-19 hang: an aliased ID was treated as lite restore.
    'aliased_as_lite_restore': ('source', aliased, '} else if (false) {'),
    # Reclassifying without clearing the legacy lite-restore flag still drops work.
    'aliased_keeps_lite_flag': ('header', aliased_entry, 'const bool sameSubmission = event.away == event.to;'),
    # A missing pending element is not evidence of aliasing.
    'unverified_as_aliased': ('source', unverified, '   if (false) {'),
    # Review P1: reserved details keep the existing path. Without the detail
    # bound they would be misclassified as NewQueuePreempt.
    'aliased_reserved_mapped': ('header', reserved,
        '\tif (event.kind != Kind::LiteRestore || sameContext)\n'),
    # ...and the original candidate's mapping rejected them as Invalid fatals.
    'aliased_reserved_invalid': ('header', reserved_body,
        '\tif (event.kind != Kind::LiteRestore || sameContext)\n\t\treturn event;\n\tevent.aliased = true;\n'
        '\tif (!event.detail) event.kind = Kind::NewQueueComplete;\n'
        '\telse if (event.detail <= 4) event.kind = Kind::NewQueueWait;\n'
        '\telse if (event.detail == 5) event.kind = Kind::NewQueuePreempt;\n'
        '\telse event.kind = Kind::Invalid;\n'),
    # Review P2: the shared handler is corrected on every engine.
    'aliased_rcs_only': ('source', engine_scope, '   } else if (io.engine==0 && runningContext!=nextContext) {'),
    # Review S2: a counted receipt is unpublished until its ready flag.
    'receipt_without_ready': ('source', ready_check, '  if (false) continue;'),
    'receipt_ready_dropped': ('source', ready, ''),
}
with tempfile.TemporaryDirectory(prefix='wex-tgl-csb-intake-') as directory:
    out = Path(directory)
    for name in ('production', *mutations):
        h, e = header, entry
        if name in mutations:
            where, old, new = mutations[name]
            text = h if where == 'header' else e
            assert text.count(old) == 1, (name, old)
            text = text.replace(old, new)
            h, e = (text, e) if where == 'header' else (h, text)
        (out/'kern_tgl_csb.hpp').write_text(h)
        (out/'intake_entry.hpp').write_text(e)
        exe = out/'test'
        subprocess.run(['clang++', '-x', 'c++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined',
                        '-fno-omit-frame-pointer', '-I'+str(out), str(root/'tests/tgl_csb_intake_fixture.inc'),
                        '-o', str(exe)], check=True)
        run = subprocess.run([str(exe)], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if name == 'production':
            assert run.returncode == 0, run.stdout
            print(run.stdout, end='')
        else:
            assert run.returncode != 0 and 'Assertion failed' in run.stdout, (name, run.stdout)
            print('CAUGHT semantic mutant:', name)
