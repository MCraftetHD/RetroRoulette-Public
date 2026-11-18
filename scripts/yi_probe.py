#!/usr/bin/env python3
"""Watch the Yoshi's Island level state through SNESRecomp's debug server.

The addresses below are the ones the game's own disassembly names
(brunovalads/yoshisisland-disassembly, disassembly/vars/ram_vars.asm, and the
world-map routine at $17E03E). They are the candidates for the two things this
project needs from the game:

  $021A  r_cur_stage        the 16-bit level index the loader is about to load.
                            level_select computes it as
                            initial_world_stage[world/2] + icon_id - 1 and
                            stores it here, so writing it after a level has
                            been chosen is the level-randomization hook.
  $0218  r_cur_world        world, doubled ("real" world = value >> 1)
  $0979                    set to non-zero when a stage tile has been selected
  $1112  r_cur_level_tile   the world-map tile the cursor is parked on
  $038C  r_level_load_type  how the level was entered
  $038E  r_cur_screen_exit  the exit being taken
  $0118  r_game_mode        the main state machine's mode
  $0121  r_stage_intro_flag set while the level's intro plays
  $0222 + stage            levels beaten (one byte per level index; non-zero
                            means cleared) - written by the results routine
  $02B8 + stage            per-level high score, written when a level is
                            cleared with a new best

Run the game with the debug server listening (SNESRECOMP_DEBUG_PORT=<port>)
and then:

    python3 scripts/yi_probe.py --port 7777

Every line is one sample, printed only when something changed, so a normal
exploration (title -> map -> a level -> the goal) reads as a short transcript.
`--set-level 0x10` instead writes that level index into $021A whenever the game
has a stage selected and has not started loading it yet, which is the cheapest
test of whether the loader honours the value.
"""

from __future__ import annotations

import argparse
import json
import socket
import sys
import time

# name -> (address, width in bytes)
BYTES = {
    "game_mode": 0x0118,
    "stage_intro": 0x0121,
    "level_load_type": 0x038C,
    "cur_screen_exit": 0x038E,
    "selected": 0x0979,
    "cur_level_tile": 0x1112,
}
WORDS = {
    "cur_world": 0x0218,
    "cur_stage": 0x021A,
}
TABLES = {
    "stages_unlocked": 0x0222,
    "stage_scores": 0x02B8,
}


class DebugServer:
    """Line-oriented JSON client for SNESRecomp's debug server."""

    def __init__(self, host: str, port: int, timeout: float = 5.0) -> None:
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.buffer = b""

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass

    def command(self, text: str) -> dict:
        self.sock.sendall((text + "\n").encode("ascii"))
        while b"\n" not in self.buffer:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise ConnectionError("the debug server closed the connection")
            self.buffer += chunk
        line, _, self.buffer = self.buffer.partition(b"\n")
        try:
            return json.loads(line.decode("utf-8", "replace"))
        except json.JSONDecodeError:
            return {"error": "unparsable reply", "raw": line.decode("utf-8", "replace")}

    def read(self, address: int, length: int) -> bytes:
        reply = self.command(f"read_ram {address:x} {length}")
        if "hex" not in reply:
            raise RuntimeError(f"read_ram {address:x} failed: {reply}")
        return bytes(int(part, 16) for part in reply["hex"].split())

    def write(self, address: int, payload: bytes) -> dict:
        return self.command(f"write_ram {address:x} {payload.hex()}")


def read_word(server: DebugServer, address: int) -> int:
    raw = server.read(address, 2)
    return raw[0] | (raw[1] << 8)


def sample(server: DebugServer) -> dict:
    state: dict[str, int] = {}
    for name, address in BYTES.items():
        state[name] = server.read(address, 1)[0]
    for name, address in WORDS.items():
        state[name] = read_word(server, address)
    stage = state["cur_stage"]
    for name, base in TABLES.items():
        # One byte per level index; the index is the level ID itself.
        state[name] = server.read(base + stage & 0xFFFF, 1)[0] if stage < 0x1000 else 0
    return state


def describe(state: dict) -> str:
    order = ("cur_world", "cur_stage", "cur_level_tile", "selected", "game_mode",
             "stage_intro", "level_load_type", "cur_screen_exit",
             "stages_unlocked", "stage_scores")
    return " ".join(
        f"{name}=0x{state[name]:04X}" if name in WORDS else f"{name}={state[name]}" for name in order)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=7777,
                        help="the port in SNESRECOMP_DEBUG_PORT")
    parser.add_argument("--interval", type=float, default=0.25, help="seconds between samples")
    parser.add_argument("--samples", type=int, default=0, help="stop after N samples (0 = run until Ctrl-C)")
    parser.add_argument("--set-level", type=lambda text: int(text, 0), default=None,
                        help="level index to write into $021A when a stage is selected")
    parser.add_argument("--quiet", action="store_true", help="only print changes to cur_stage")
    args = parser.parse_args()

    try:
        server = DebugServer(args.host, args.port)
    except OSError as exc:
        print(f"could not reach the debug server on {args.host}:{args.port}: {exc}", file=sys.stderr)
        print("start the game with SNESRECOMP_DEBUG_PORT=<port> in its environment", file=sys.stderr)
        return 2

    print(f"connected to {args.host}:{args.port}; watching the Yoshi's Island level state")
    previous: dict | None = None
    written_for_stage = None
    try:
        count = 0
        while args.samples <= 0 or count < args.samples:
            state = sample(server)

            if args.set_level is not None and state["selected"] != 0 and written_for_stage != state["cur_stage"]:
                payload = bytes((args.set_level & 0xFF, (args.set_level >> 8) & 0xFF))
                reply = server.write(WORDS["cur_stage"], payload)
                print(f"wrote $021A = 0x{args.set_level:04X} (was 0x{state['cur_stage']:04X}) -> "
                      f"{reply if 'error' in reply else 'ok'}")
                written_for_stage = args.set_level

            if previous is None or (not args.quiet and state != previous) or (
                    args.quiet and state["cur_stage"] != previous["cur_stage"]):
                print(describe(state), flush=True)
            previous = state
            count += 1
            time.sleep(args.interval)
    except KeyboardInterrupt:
        print("\nstopped")
    except (ConnectionError, RuntimeError) as exc:
        print(f"probe stopped: {exc}", file=sys.stderr)
        return 1
    finally:
        server.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
