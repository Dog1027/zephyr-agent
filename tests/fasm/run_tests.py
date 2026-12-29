#!/usr/bin/env python3
"""Host tests for app/src/fasm.c, fsim.c and isa/riscv. Run inside the dev container: just test-asm"""

import glob
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.join(HERE, "..", "..", "app")
SOURCES = ["fasm.c", "fsim.c", "isa/riscv/asm.c", "isa/riscv/sim.c"]
HEAD = ".func f\n\n"  # the code under test starts at line 3
REGS = [f"a{i}" for i in range(7)] + [f"t{i}" for i in range(7)]
FIELDS = {"time_ms": 0, "temp": 4, "gpio": 8, **{f"s{i}": 12 + 4 * i for i in range(8)}}
PINS = {"fan": 10, "led": 8}
CALLS = ["pin_set", "pin_get", "four"]
R_OPS = "add sub and or xor sll srl sra slt sltu mul div divu rem remu".split()
I_OPS = "addi andi ori xori slti sltiu".split()
S_OPS = "slli srli srai".split()
# Without the i, as GNU as
I_OPS += "add and or xor slt sltu".split()
S_OPS += "sll srl sra".split()
B_OPS = "beq bne blt bge bltu bgeu bgt ble bgtu bleu".split()
Z_OPS = "beqz bnez bltz bgez bgtz blez".split()
LI_EDGES = [0, 1, -1, 2047, 2048, -2048, -2049, 4095, 4096, 0x7FF, 0x800, 0xFFF, 0x1000, 0x17FF,
            0x1800, 0x7FFFF7FF, 0x7FFFF800, 0x7FFFFFFF, -0x80000000, 0x80000000, 0xFFFFF7FF,
            0xFFFFF800, 0xFFFFFFFF, 0x60004008, 0x12345678]

# (code after HEAD, expected line, expected error code)
REJECT = [
    # names and permissions
    ("lw t0, ctx.nope\nret", 3, "NAME"),
    ("lw t0, GPIO_ENABLE\nret", 3, "SYNTAX"),
    ("li t0, 1\nsw t0, GPIO_OUT_W1TS\nret", 4, "SYNTAX"),
    ("li t0, lamp\nret", 3, "NAME"),
    ("lw t0, 0x60004008\nret", 3, "SYNTAX"),
    ("lw t0, 4(a0)\nret", 3, "SYNTAX"),
    ("lw t0, ctx.temp(a0)\nret", 3, "SYNTAX"),
    ("lw t0, ctx.temp+4\nret", 3, "SYNTAX"),
    ("li t0, 1\nsw t0, ctx.temp\nret", 4, "PERM"),
    ("li t0, 1 ; one\nret", 3, "SYNTAX"),
    ("li t0, 1 // one\nret", 3, "SYNTAX"),
    ("li a0, button\nli a1, 1\ncall pin_set\nret", 5, "PIN"),  # an input
    # shared values
    ("lw t0, ctx.humidity\nsw t0, ctx.humidity\nret", 4, "NAME"),
    ("li t0, 1\nsw t0, ctx.new\nret", 4, "NAME"),
    (".out new\nli t0, 1\nsw t0, ctx.light\nret", 5, "NAME"),
    (".out light\nret", 3, "VAR_BUSY"),
    (".out temp\nret", 3, "DIRECTIVE"),
    (".out s0\nret", 3, "DIRECTIVE"),
    (".out\nret", 3, "DIRECTIVE"),
    (".out a.b\nret", 3, "DIRECTIVE"),
    (".out " + "x" * 16 + "\nret", 3, "DIRECTIVE"),
    (".out a b\nret", 3, "SYNTAX"),
    ("li t0, 1\n.out new\nret", 4, "DIRECTIVE"),
    ("".join(f".out v{i}\n" for i in range(7)) + "ret", 9, "TOO_LARGE"),
    # jumps
    ("li t0, 1\nbeqz t0, b\nli t1, 1\nret\na:\nmv t2, t1\nret\nb:\nj a", 11, "UNINIT"),  # t1 is not written at b
    ("j b\na:\nmv t2, t1\nb:\nli t1, 1\nbnez t1, a\nret", 5, "UNINIT"),
    ("li a0, led\nli a1, 1\na:\ncall pin_set\nj a", 6, "PIN"),  # not known in the second round
    ("j nowhere", 3, "LABEL"),
    ("j x\nx:\nx:\nret", 5, "LABEL"),
    ("j 8\nret", 3, "SYNTAX"),
    ("j " + "x" * 32 + "\nret", 3, "LABEL"),
    ("\n".join(f"l{i}:" for i in range(33)) + "\nret", 35, "LABEL"),
    # end of the program
    ("li t0, 1", 3, "NO_RET"),
    ("", 1, "NO_RET"),  # the empty line is not sent
    ("j end\nend:", 4, "NO_RET"),
    ("li t0, 1\nbeq t0, t0, end\nend: ret\nli t0, 1", 6, "NO_RET"),
    # read before write
    ("add t0, t1, t2\nret", 3, "UNINIT"),
    ("mv t0, t0\nret", 3, "UNINIT"),
    ("li t0, 1\nble t0, t1, x\nx: ret", 4, "UNINIT"),
    ("li t1, 1\nble t0, t1, x\nx: ret", 4, "UNINIT"),
    ("blez t0, x\nx: ret", 3, "UNINIT"),
    ("beqz zero, zero, x\nx: zero: ret", 3, "SYNTAX"),
    ("sw t0, ctx.s0\nret", 3, "UNINIT"),
    ("li t0, 1\nbeq t0, zero, x\nli t1, 1\nx:\nmv t2, t1\nret", 7, "UNINIT"),
    ("li t0, 1\nbeq t0, zero, x\nli t1, 1\nret\nx:\nmv t2, t1\nret", 8, "UNINIT"),
    # registers
    ("li a7, 1\nret", 3, "REG"),
    ("li zero, 1\nret", 3, "REG"),
    *[(f"li {r}, 1\nret", 3, "REG") for r in ("sp", "ra", "gp", "tp", "s0", "s1", "x5", "a8", "t7")],
    # ranges
    ("li t0, 1\naddi t0, t0, 2048\nret", 4, "RANGE"),
    ("li t0, 1\nadd t0, t0, 2048\nret", 4, "RANGE"),
    ("li t0, 1\nsll t0, t0, 32\nret", 4, "RANGE"),
    ("li t0, 1\nsub t0, t0, 1\nret", 4, "SYNTAX"),
    ("li t0, 1\nmul t0, t0, 3\nret", 4, "SYNTAX"),
    ("li t0, 1\naddi t0, t0, -2049\nret", 4, "RANGE"),
    ("li t0, 1\nandi t0, t0, 0xFFF\nret", 4, "RANGE"),
    ("li t0, 1\nslli t0, t0, 32\nret", 4, "RANGE"),
    ("li t0, 1\nsrai t0, t0, -1\nret", 4, "RANGE"),
    ("li t0, 0x100000000\nret", 3, "RANGE"),
    ("li t0, -2147483649\nret", 3, "RANGE"),
    ("li t0, 99999999999999999999999\nret", 3, "RANGE"),
    ("fail 0", 3, "RANGE"),
    ("fail 256", 3, "RANGE"),
    # calls
    ("call nope\nret", 3, "NAME"),
    ("call\nret", 3, "NAME"),
    ("call 8\nret", 3, "NAME"),
    ("call pin_set\nret", 3, "UNINIT"),
    ("li a0, led\ncall pin_set\nret", 4, "UNINIT"),
    ("li a0, 1\nli a1, 1\nli a2, 1\ncall four\nret", 6, "UNINIT"),
    ("li a1, 1\nlw a0, ctx.temp\ncall pin_set\nret", 5, "PIN"),
    ("li a1, 1\nli a0, 9\ncall pin_set\nret", 5, "PIN"),
    ("li a1, 1\nli a0, -248\ncall pin_set\nret", 5, "PIN"),
    ("li a0, led\ncall pin_get\nli a1, 1\ncall pin_set\nret", 6, "PIN"),
    ("li a0, led\nli a1, 1\nbeqz a1, x\nli a0, fan\nx:\ncall pin_set\nret", 8, "PIN"),
    # used by another function
    ("li a0, water_pump\nli a1, 0\ncall pin_set\nret", 5, "GPIO_BUSY"),
    # size: 127 instructions + ret (2 words) = 129
    ("li t0, 1\n" * 127 + "ret", 130, "TOO_LARGE"),
    # unsupported instructions
    *[(f"{i}\nret", 3, "INSN") for i in (
        "ecall", "ebreak", "fence.i", "csrr t0, mstatus", "jal x", "jalr t0", "la t0, x",
        "lb t0, ctx.temp", "sh t0, ctx.s0", "lui t0, 1", "auipc t0, 0", "wfi", "mret", "ADD t0")],
    # syntax
    ("li t0 1\nret", 3, "SYNTAX"),
    ("li t0, 1 2\nret", 3, "SYNTAX"),
    ("li t0, 12abc\nret", 3, "SYNTAX"),
    ("li t0, 0x\nret", 3, "SYNTAX"),
    ("li t0, 1; ret", 3, "SYNTAX"),
    ("add t0, , t1\nret", 3, "SYNTAX"),
    (", ret", 3, "SYNTAX"),
    ("ret ret", 3, "SYNTAX"),
    # directives
    (".func g\nret", 3, "DIRECTIVE"),
    (".period 20\nret", 3, "DIRECTIVE"),
    (".nope\nret", 3, "DIRECTIVE"),
    (".word 0x73\nret", 3, "DIRECTIVE"),
    (".test ctx.temp=1 -> led=on\nret", 3, "DIRECTIVE"),
]

# Complete programs, including the header
REJECT_WHOLE = [
    ("", 0, "DIRECTIVE"),
    ("ret", 1, "DIRECTIVE"),
    (".out x\n.func f\nret", 1, "DIRECTIVE"),
    (".func 1f\nret", 1, "DIRECTIVE"),
    (".func a.b\nret", 1, "DIRECTIVE"),
    (".func " + "x" * 32 + "\nret", 1, "DIRECTIVE"),
]

THRESHOLD = """\
.func   fan                     # on above 60, off below 55

        lw   t0, ctx.temp
        li   t1, 60
        li   t2, 55
        blt  t1, t0, on
        blt  t0, t2, off
        ret
on:
        li   a0, fan
        li   a1, 1
        call pin_set
        ret
off:
        li   a0, fan
        li   a1, 0
        call pin_set
        ret
"""


def assemble(cli, programs):
    data = "".join(p + "\n%%\n" for p in programs).encode()
    out = subprocess.run([cli], input=data, stdout=subprocess.PIPE, check=True).stdout
    lines = out.decode().splitlines()
    assert len(lines) == len(programs), (len(lines), len(programs))
    return lines


def words(line):
    assert line.startswith("OK "), line
    return [int(w, 16) for w in line.split("|")[0].split()[3:]]


def to_gnu(line):
    """Translate one line of our dialect to standard assembly"""
    op, _, rest = line.partition(" ")
    if op == "ret":
        return "li a0, 0\njr s3"
    if op == "fail":
        return f"li a0, {rest}\njr s3"
    if op == "call":
        return f"li a7, {CALLS.index(rest)}\njalr ra, 0(s4)"
    if op in ("lw", "sw"):
        r, name = rest.split(", ")
        return f"{op} {r}, {FIELDS[name[4:]]}(s2)"
    if op == "li" and rest.split(", ")[1] in PINS:
        return f"li {rest.split(', ')[0]}, {PINS[rest.split(', ')[1]]}"
    return line


def gnu_words(prefix, lines, tmp):
    src = os.path.join(tmp, "gnu.s")
    with open(src, "w") as f:
        f.write(".option norvc\n.option norelax\n" + "\n".join(lines) + "\n")
    obj, binary = os.path.join(tmp, "gnu.o"), os.path.join(tmp, "gnu.bin")
    subprocess.run([prefix + "as", "-march=rv32im", "-mabi=ilp32", src, "-o", obj], check=True)
    subprocess.run([prefix + "objcopy", "-O", "binary", "-j", ".text", obj, binary], check=True)
    with open(binary, "rb") as f:
        data = f.read()
    return [int.from_bytes(data[i:i + 4], "little") for i in range(0, len(data), 4)]


def random_program(rng, tag):
    init = [f"li {r}, {rng.choice(LI_EDGES + [rng.randint(-2**31, 2**32 - 1)])}" for r in REGS]
    body, labels, used = [], 0, set()
    reg = lambda: rng.choice(REGS)
    src = lambda: rng.choice(REGS + ["zero"])
    for _ in range(rng.randint(0, 45)):
        kind = rng.randrange(10)
        if kind == 0:
            body.append(f"{rng.choice(R_OPS)} {reg()}, {src()}, {src()}")
        elif kind == 1:
            value = rng.choice([-2048, -1, 0, 2047, rng.randint(-2048, 2047)])
            body.append(f"{rng.choice(I_OPS)} {reg()}, {src()}, {value}")
        elif kind == 2:
            body.append(f"{rng.choice(S_OPS)} {reg()}, {src()}, {rng.choice([0, 1, 31])}")
        elif kind == 3:
            name = rng.choice([f"ctx.{f}" for f in FIELDS])
            body.append(f"lw {reg()}, {name}")
        elif kind == 4:
            name = rng.choice([f"ctx.s{i}" for i in range(8)])
            body.append(f"sw {src()}, {name}")
        elif kind == 5:
            n = labels + rng.randrange(4)
            used.add(n)
            body.append(f"{rng.choice(B_OPS)} {src()}, {src()}, {tag}_{n}" if rng.random() < 0.7
                        else f"{rng.choice(Z_OPS)} {src()}, {tag}_{n}")
        elif kind == 6:
            body.append(f"{tag}_{labels}:")
            labels += 1
        elif kind == 7:
            body.append(f"mv {reg()}, {src()}")
        elif kind == 8:
            body += rng.choice([["call pin_get"], ["call four"], [f"li a0, {rng.choice(list(PINS))}", "call pin_set"]])
        else:
            used.add(labels)
            body.append(rng.choice([f"j {tag}_{labels}", f"fail {rng.randint(1, 255)}", "ret"]))
    while labels <= max(used, default=-1):
        body.append(f"{tag}_{labels}:")
        labels += 1
    return init + body + ["ret"]


def test_encoding(cli, prefix, tmp):
    programs = []
    # Every instruction with every register in every position
    singles = [f"{op} {a}, {b}, {c}" for op in R_OPS for a, b, c in
               zip(REGS, REGS[3:] + REGS[:3], REGS[7:] + REGS[:7])]
    singles += [f"{op} {r}, {r}, {v}" for op in I_OPS for r in REGS for v in (-2048, -1, 0, 1, 2047)]
    singles += [f"{op} {r}, {r}, {v}" for op in S_OPS for r in REGS for v in range(32)]
    singles += [f"li {r}, {v}" for r in REGS for v in LI_EDGES]
    singles += [f"lw {r}, ctx.{f}" for r in REGS for f in FIELDS]
    singles += [f"sw {r}, ctx.s{i}" for r in REGS for i in range(8)]
    init = [f"li {r}, 0" for r in REGS]
    for i in range(0, len(singles), 50):
        programs.append(init + singles[i:i + 50] + ["ret"])
    # Every branch at every distance up to the size limit
    for op in B_OPS + Z_OPS + ["j"]:
        for n in range(0, 124, 1 if op in ("beq", "j") else 9):
            tag = f"d_{op}_{n}"
            jump = (f"j {tag}" if op == "j" else f"{op} t0, {tag}" if op in Z_OPS
                    else f"{op} t0, t1, {tag}")
            programs.append(["li t0, 1", "li t1, 2", jump] + ["mv t2, t0"] * n
                            + [f"{tag}:", "ret"] if n <= 123 else [])
    rng = random.Random(1)
    programs += [random_program(rng, f"r{i}") for i in range(3000)]

    ours = assemble(cli, [HEAD + "\n".join(p) for p in programs])
    # Random programs may exceed 128 words; those must be rejected for exactly that
    kept = [(p, o) for p, o in zip(programs, ours) if not o.startswith("ERR")]
    for p, o in zip(programs, ours):
        assert o.startswith("OK") or "TOO_LARGE" in o, (o, p)
    expected = gnu_words(prefix, [to_gnu(line) for p, _ in kept for line in p], tmp)
    pos = 0
    for p, o in kept:
        got = words(o)
        assert got == expected[pos:pos + len(got)], ("differs from GNU as", p)
        pos += len(got)
    assert pos == len(expected)
    assert len(kept) > 2500, len(kept)
    return f"{len(kept)} programs, {pos} instructions identical to GNU as"


def test_loops(cli, prefix, tmp):
    """The jumps back, compared with GNU as"""
    bodies = [[op + " t0, " + ("t1, " if op in B_OPS else "") + "back" if op != "j" else "j back"] for op in [*B_OPS, *Z_OPS, "j"]]
    n = 0
    for size in (0, 1, 7, 100):
        for jump in bodies:
            program = ["li t0, 1", "li t1, 2", "back:"] + ["div t2, t0, t1"] + ["mv t2, t0"] * size + jump + ["ret"]
            gnu = program[:-2] + [f"addi s5, s5, -{10 + size + 4}", "bgez s5, .+8", "jr s6"] + program[-2:]
            got = words(assemble(cli, [HEAD + "\n".join(program)])[0])
            assert got == gnu_words(prefix, [to_gnu(line) for line in gnu], tmp), program
            n += 1
    return f"{n} loops identical to GNU as"


def test_reject(cli):
    cases = [(HEAD + c, line, code) for c, line, code in REJECT] + REJECT_WHOLE
    for (src, line, code), out in zip(cases, assemble(cli, [c[0].rstrip("\n") for c in cases])):
        assert out.startswith(f"ERR {line} {code} "), f"{src!r}\n expected {line} {code}, got {out}"
    return f"{len(cases)} invalid programs rejected with the right line and code"


def test_accept(cli):
    fan, crlf, limit, const = assemble(cli, [
        THRESHOLD,
        THRESHOLD.replace("\n", "\r\n"),
        HEAD + "li t0, 1\n" * 126 + "ret",
        HEAD + "li a0, led\nli a1, 1\ncall pin_set\ncall pin_set\nli a0, 10\ncall pin_set\nret",
    ])
    assert fan.startswith("OK fan 0x400 "), fan
    assert crlf == fan, crlf
    assert len(words(limit)) == 128, limit
    assert const.startswith("OK f 0x500 "), const
    # The examples in the documentation
    examples = []
    for name in ("README.md", "README.zh-TW.md", "docs/assembly.md"):
        with open(os.path.join(HERE, "..", "..", name), encoding="utf-8") as f:
            found = re.findall(r"```asm\n(.*?)\n```", f.read(), re.S)
        assert found, f"no example in {name}"
        examples += found
    for source, out in zip(examples, assemble(cli, examples)):
        assert out.startswith("OK "), f"{source}\n{out}"
    return f"CRLF, size limit, constants, {len(examples)} examples in the documentation"


# (code, steps, expected result after each step: fail number, led, fan, s0, s1)
COUNT = "lw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\n"
LED_ON, LED_OFF = ("li a0, led\nli a1, %d\ncall pin_set\n" % on for on in (1, 0))
SIMULATE = [
    # state, inputs and pins are kept from step to step
    (COUNT + "ret", ["x3", "x20"], ["0 off off 3 0", "0 off off 23 0"]),
    (COUNT + "ret", ["s0=7", "s0=-2"], ["0 off off 8 0", "0 off off -1 0"]),
    ("lw t0, ctx.temp\nsw t0, ctx.s1\nret", ["temp=9", "x1"], ["0 off off 0 9"] * 2),
    ("lw t0, ctx.temp\nbeqz t0, x\n" + LED_ON + "x: ret", ["temp=0", "temp=1", "temp=0"],
     ["0 off off 0 0", "0 on off 0 0", "0 on off 0 0"]),
    # every write counts, in order
    (LED_ON + LED_OFF + "ret", ["x1"], ["0 off off 0 0"]),
    (LED_OFF + LED_ON + "ret", ["x1"], ["0 on off 0 0"]),
    (LED_ON + "li a0, fan\ncall pin_set\nli a1, 0\ncall pin_set\nret", ["x1"], ["0 on off 0 0"]),
    # time advances by 10 ms per call, and can be set
    ("lw t0, ctx.time_ms\nsw t0, ctx.s0\nret", ["x1", "x5", "time_ms=1000 x2"],
     ["0 off off 0 0", "0 off off 50 0", "0 off off 1010 0"]),
    # outputs are read back
    (LED_ON + "call pin_get\nsw a0, ctx.s0\nli a0, fan\ncall pin_get\nsw a0, ctx.s1\nret", ["x1"], ["0 on off 1 0"]),
    # shared values: humidity is written by another function, new and v5 by this one
    (".out new\n.out new\nlw t0, ctx.humidity\nsw t0, ctx.new\nlw t1, ctx.new\nsw t1, ctx.s0\nret",
     ["humidity=65", "humidity=-1"], ["0 off off 65 0", "0 off off -1 0"]),
    ("".join(f".out v{i}\n" for i in range(6)) + "li t0, 5\nsw t0, ctx.v5\nsw t0, ctx.v0\nlw t1, ctx.light\n"
     "sw t1, ctx.s0\nlw t1, ctx.v5\nsw t1, ctx.s1\nret", ["light=3"], ["0 off off 3 5"]),
    # loops: backwards, nested, entered in the middle, and endless ones
    ("li t0, 5\nli t1, 0\na:\nadd t1, t1, t0\naddi t0, t0, -1\nbnez t0, a\nsw t1, ctx.s0\nret", ["x1"], ["0 off off 15 0"]),
    ("li t0, 0\nj test\na:\naddi t0, t0, 1\ntest:\nlw t1, ctx.temp\nblt t0, t1, a\nsw t0, ctx.s0\nret",
     ["temp=0", "temp=7", "temp=70000"], ["0 off off 0 0", "0 off off 7 0", "0 off off 70000 0"]),
    ("li t0, 0\nli t1, 0\nb:\nli t2, 0\na:\naddi t0, t0, 1\naddi t2, t2, 1\nblt t2, t1, a\naddi t1, t1, 1\n"
     "li t3, 4\nble t1, t3, b\nsw t0, ctx.s0\nret", ["x1"], ["0 off off 11 0"]),
    ("lw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\na: j a", ["x1", "s0=5 x3"], ["256 off off 1 0", "256 off off 6 0"]),
    # the longest one: the offset has all bits
    ("li t0, 3\na:\n" + "addi t1, t0, 1\n" * 118 + "addi t0, t0, -1\nbnez t0, a\nret", ["x1"], ["0 off off 0 0"]),
    ("li t0, 2\na:\ncall time_us\nmv t1, a0\nli a0, 30\ncall delay_us\ncall time_us\nsub t1, a0, t1\nsw t1, ctx.s0\n"
     "addi t0, t0, -1\nbnez t0, a\nret", ["x1"], ["0 off off 30 0"]),
    ("li t0, 20\na:\nli a0, led\nli a1, 1\ncall pin_set\nli a0, 500\ncall delay_us\nli a0, led\nli a1, 0\ncall pin_set\nli a0, 500\n"
     "call delay_us\naddi t0, t0, -1\nbnez t0, a\nret", ["count"], ["0 off off 0 0 40 20000"]),
    # a failure ends the step
    (COUNT + "li t1, 3\nblt t0, t1, ok\nfail 42\nok: ret", ["x2", "x5"],
     ["0 off off 2 0", "42 off off 3 0"]),
]
THRESHOLD_STEPS = (["temp=60", "temp=61", "temp=55 x100", "temp=54"], ["off", "on", "on", "off"])


def with_steps(program, steps):
    return program.rstrip("\n") + "".join(f"\n%step {s}" for s in steps)


def results(line):
    return line.split("|")[1:]


def test_simulate(cli):
    out = assemble(cli, [with_steps(HEAD + c, steps) for c, steps, _ in SIMULATE]
                   + [with_steps(THRESHOLD, THRESHOLD_STEPS[0])])
    for (src, steps, expected), line in zip(SIMULATE, out):
        assert results(line) == expected, f"{src}\n{steps}\n{expected}: {line}"
    assert [r.split()[2] for r in results(out[-1])] == THRESHOLD_STEPS[1], out[-1]
    return f"{len(out)} programs"


def main():
    found = sorted(glob.glob("/opt/toolchains/zephyr-sdk-*/gnu/riscv64-zephyr-elf/bin/*-as"))
    if not found:
        sys.exit("GNU RISC-V assembler not found: run this inside the dev container")
    prefix = found[-1][:-2]
    jobs = min(8, os.cpu_count() or 1)
    iterations = int(os.environ.get("FUZZ_ITERATIONS", "2000000"))

    tmp = tempfile.mkdtemp(prefix="fasm-")
    try:
        cc = ["gcc", "-std=c11", "-g", "-Wall", "-Wextra", "-Werror", "-I" + APP + "/include",
              "-fsanitize=address,undefined", "-fno-sanitize-recover=all", *(APP + "/src/" + f for f in SOURCES)]
        cli, fuzz = tmp + "/cli", tmp + "/fuzz"
        with ThreadPoolExecutor() as pool:
            for job in [pool.submit(subprocess.run, cc + [HERE + "/fasm_cli.c", "-o", cli], check=True),
                        pool.submit(subprocess.run, cc + ["-O2", HERE + "/fuzz.c", "-o", fuzz], check=True)]:
                job.result()

            def run_fuzz(seed):
                r = subprocess.run([fuzz, str(iterations // jobs), str(seed)], stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, text=True)
                assert r.returncode == 0, r.stdout[-4000:]
                return r.stdout.strip()

            tests = [("encoding", pool.submit(test_encoding, cli, prefix, tmp)),
                     ("loops", pool.submit(test_loops, cli, prefix, tempfile.mkdtemp(dir=tmp))),
                     ("reject", pool.submit(test_reject, cli)),
                     ("simulate", pool.submit(test_simulate, cli)),
                     ("accept", pool.submit(test_accept, cli))]
            tests += [("fuzz", pool.submit(run_fuzz, s)) for s in range(1, jobs + 1)]
            failed = 0
            for name, job in tests:
                try:
                    print(f"[PASS] {name}: {job.result()}")
                except (AssertionError, subprocess.CalledProcessError) as e:
                    failed += 1
                    print(f"[FAIL] {name}: {e}")
        return 1 if failed else 0
    finally:
        shutil.rmtree(tmp)


if __name__ == "__main__":
    sys.exit(main())
