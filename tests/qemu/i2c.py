#!/usr/bin/env python3
"""A program that uses i2c_read and i2c_write with the simulated EEPROM of i2c.overlay."""

import sys

from board import Board, call, reply

PROGRAM = """load <<EOF
.func eeprom
# write 3 bytes from register 4 on
li a0, 0x50
li a1, 4
li a2, 0x923456
li a3, 3
call i2c_write
sw a0, ctx.s0
# read them again
li a0, 0x50
li a2, 3
call i2c_read
sw a0, ctx.s1
# only the last two
li a0, 0x50
li a1, 5
li a2, 2
call i2c_read
sw a0, ctx.s2
# nobody has this address
li a0, 0x51
call i2c_read
sw a0, ctx.s3
li a0, 0x51
call i2c_write
sw a0, ctx.s4
# too many bytes
li a0, 0x50
li a2, 4
call i2c_read
sw a0, ctx.s5
ret
EOF"""
EXPECTED = f"s0=0 s1={0x923456} s2={0x3456} s3=-1 s4=-1 s5=-1"


def test(b):
    b.wait(r"輸入 /help 查看說明\n")
    b.wait(r"> ")
    b.say("/model x")
    out, req = b.say("測試", [call("man asm"), call(PROGRAM), reply("好")], ["y"])
    manual = req[1]["messages"][-1]["content"]
    assert "\ncall i2c_read - a0 = device address" in manual, manual
    assert f"ok: eeprom ran once, result: {EXPECTED}" in out, out
    # The shell of Zephyr sees the same
    out, _ = b.say("! i2c read i2c@100 50 4 3")
    assert "92 34 56" in out, out


def main():
    board = Board(sys.argv[1])
    try:
        test(board)
    except AssertionError as e:
        print(f"[FAIL] {e}\n--- last output ---\n{board.log[-1500:]}")
        return 1
    finally:
        board.proc.kill()
    print("I2C TEST PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
