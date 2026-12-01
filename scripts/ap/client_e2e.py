"""End-to-end test of Ship2Ship's Archipelago client against a real Archipelago server on this machine.

  client_e2e.py --ap-core <Archipelago folder> --harness <comboApClientHarness.exe> --ids <ids.json> --work <folder>
                [--two <AP_x.zip of two Ship2Ship slots>] [--start-inventory <AP_x.zip of a solo slot with a start
                inventory>] [--mixed <AP_x.zip of Ship2Ship + APQuest>] [--port 38299]
                [--wss [--openssl openssl]]

Run it with the Python of the Archipelago venv (it needs the `websockets` package). The server is Archipelago's own
MultiServer.py, bound to the loopback range (127.x.x.x) only and stopped when the script ends. Each Ship2Ship slot is the real client
(combo/net/ComboArchipelago.cpp) over a fake game (combo/tests/ComboApClientHarness.cpp); an extra websocket client
connects as the same slot and records what the server itself delivered, so the harness is checked against the server's
own list and not only against itself.

The zips are what Archipelago's Generate.py writes: the multidata and one <room>_P<n>_<slot>.ship2ship.json per slot.
"""
import argparse
import asyncio
import collections
import json
import os
import pathlib
import queue
import re
import subprocess
import sys
import threading
import time
import uuid
import zipfile

import websockets

PHASE_OFF = 0
PHASE_CONNECTED = 2
PHASE_REFUSED = 3
PHASE_WRONG_ROOM = 4
ITEMS_HANDLING = 0b101
# The console's colours (combo/net/ComboApConsole.h; Archipelago's own palette), as 0xAARRGGBB.
COLOR_SELF = 0xFFEE00EE  # magenta
COLOR_PLAYER = 0xFFFAFAD2  # yellow
COLOR_LOCATION = 0xFF00FF7F  # green
ITEM_COLORS = {0xFFAF99EF, 0xFF6D8BE8, 0xFFFA8072, 0xFF00EEEE}  # progression, useful, trap, filler
TAGS = {"oot": " (OoT)", "mm": " (MM)"}
TIMEOUT = 30
SERVER_START_TIMEOUT = 90


class Check:
    def __init__(self):
        self.results = []

    def __call__(self, name, ok, detail=""):
        self.results.append((name, bool(ok), detail))
        print(("PASS " if ok else "FAIL ") + name + (f"  [{detail}]" if detail and not ok else ""), flush=True)

    def failed(self):
        return [r for r in self.results if not r[1]]


def wait_until(predicate, timeout=TIMEOUT, interval=0.1):
    end = time.time() + timeout
    while time.time() < end:
        value = predicate()
        if value:
            return value
        time.sleep(interval)
    return None


class Server:
    """Archipelago's MultiServer on a loopback address, one multidata, with a savefile so it can be restarted."""

    def __init__(self, python, core, multidata, port, log, extra=(), host="127.0.0.1"):
        self.cmd = [python, "MultiServer.py", "--host", host, "--port", str(port), *extra, str(multidata)]
        self.core = core
        self.log = pathlib.Path(log)
        self.host = host
        self.port = port
        self.process = None

    def start(self):
        self.log.parent.mkdir(parents=True, exist_ok=True)
        out = open(self.log, "ab")
        self.process = subprocess.Popen(self.cmd, cwd=self.core, stdout=out, stderr=subprocess.STDOUT)
        listening = f"server listening on {self.host}:{self.port}"
        if not wait_until(lambda: listening in self.log.read_text(errors="replace"), SERVER_START_TIMEOUT, 0.5):
            raise RuntimeError("the server did not start; see " + str(self.log))

    def stop(self):
        if self.process and self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(10)
            except subprocess.TimeoutExpired:
                self.process.kill()
        self.process = None

    def text(self):
        return self.log.read_text(errors="replace")


class Harness:
    """The real client over a fake game, driven through stdin."""

    def __init__(self, exe, slot, seed_name, server, state, cache, password="", extra=()):
        self.slot = slot
        self.cmd = [str(exe), "--slot", slot, "--seed-name", seed_name, "--server", server, "--state", str(state),
                    "--cache", str(cache), *extra]
        if password:
            self.cmd += ["--password", password]
        self.lines = queue.Queue()
        self.console_dumps = queue.Queue()
        self.hint_dumps = queue.Queue()
        self.log_lines = []
        # stderr gets its own pipe: the websocket library logs to stderr from its own thread, and merged into stdout
        # its text could land inside a STATE line.
        self.process = subprocess.Popen(self.cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE, text=True, bufsize=1)
        threading.Thread(target=self._read, daemon=True).start()
        threading.Thread(target=self._read_stderr, daemon=True).start()

    def _read(self):
        for line in self.process.stdout:
            line = line.rstrip("\n")
            try:
                if line.startswith("STATE "):
                    self.lines.put(json.loads(line[6:]))
                elif line.startswith("HINTS "):
                    self.hint_dumps.put(json.loads(line[6:]))
                elif line.startswith("CONSOLE "):
                    self.console_dumps.put(json.loads(line[8:])["lines"])
                else:
                    self.log_lines.append(line)
            except (json.JSONDecodeError, KeyError) as error:
                self.log_lines.append(f"unreadable line ({error}): {line[:200]}")

    def _read_stderr(self):
        for line in self.process.stderr:
            self.log_lines.append(line.rstrip("\n"))

    def send(self, command):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()

    def dump(self):
        while not self.lines.empty():
            self.lines.get_nowait()
        self.send("dump")
        try:
            return self.lines.get(timeout=10)
        except queue.Empty:
            raise RuntimeError(f"{self.slot}: no state; log tail: {self.log_lines[-5:]}")

    def say(self, text):
        """A line typed into the console: chat, a "!" server command or a "/" client command."""
        self.send("say " + text)

    def console(self):
        """The console's lines, each {"text": ..., "spans": [{"color": ..., "text": ...}]}."""
        while not self.console_dumps.empty():
            self.console_dumps.get_nowait()
        self.send("console")
        try:
            return self.console_dumps.get(timeout=10)
        except queue.Empty:
            raise RuntimeError(f"{self.slot}: no console; log tail: {self.log_lines[-5:]}")

    def hints(self):
        """The slot's hints as the client keeps them for the hint tracker: a list of dicts, open ones first."""
        while not self.hint_dumps.empty():
            self.hint_dumps.get_nowait()
        self.send("hints")
        try:
            return self.hint_dumps.get(timeout=10)["hints"]
        except queue.Empty:
            raise RuntimeError(f"{self.slot}: no hints; log tail: {self.log_lines[-5:]}")

    def toasts(self):
        return self.dump()["game"]["toasts"]

    def console_texts(self):
        return [line["text"] for line in self.console()]

    def console_has(self, needle):
        """The first console line that holds `needle` and is not the echo of what was typed, or None."""
        for line in self.console():
            if needle in line["text"] and not line["text"].startswith("> "):
                return line
        return None

    def granted(self):
        return [g["name"] + TAGS[g["game"]] for g in self.dump()["game"]["granted"]]

    def phase(self):
        return self.dump()["status"]["phase"]

    def quit(self):
        try:
            self.send("quit")
            self.process.wait(10)
        except Exception:
            self.process.kill()


class Observer:
    """A second websocket client of a slot: what the server delivers to it is what the real client must act on."""

    def __init__(self, port, slot, game, ids):
        self.port, self.slot, self.game = port, slot, game
        self.item_names = {v: k for k, v in ids["items"].items()}
        self.received = {}  # the server's list: index -> item name
        self.location_names = set()  # the slot's locations, from the server's Connected packet
        self.all_location_names = {v: k for k, v in ids["locations"].items()}
        self.stop = threading.Event()
        self.thread = threading.Thread(target=lambda: asyncio.run(self._run()), daemon=True)
        self.thread.start()

    async def _run(self):
        # The server restarts in one test: reconnect, as a client does, and read the list again.
        while not self.stop.is_set():
            try:
                await self._session()
            except (OSError, websockets.exceptions.WebSocketException):
                await asyncio.sleep(0.5)

    async def _session(self):
        async with websockets.connect(f"ws://127.0.0.1:{self.port}", max_size=None) as ws:
            while not self.stop.is_set():
                try:
                    raw = await asyncio.wait_for(ws.recv(), 0.2)
                except asyncio.TimeoutError:
                    continue
                for packet in json.loads(raw):
                    if packet["cmd"] == "RoomInfo":
                        await ws.send(json.dumps([{
                            "cmd": "Connect", "game": self.game, "name": self.slot, "uuid": str(uuid.uuid4()),
                            "password": None, "version": {"major": 0, "minor": 6, "build": 4, "class": "Version"},
                            "items_handling": ITEMS_HANDLING, "tags": ["Tracker"], "slot_data": False}]))
                    elif packet["cmd"] == "Connected":
                        every = packet["missing_locations"] + packet["checked_locations"]
                        self.location_names = {self.all_location_names[i] for i in every if i in self.all_location_names}
                    elif packet["cmd"] == "ReceivedItems":
                        for offset, item in enumerate(packet["items"]):
                            self.received[packet["index"] + offset] = self.item_names.get(item["item"], "?")

    def names(self):
        return [self.received[index] for index in sorted(self.received)]

    def close(self):
        self.stop.set()
        self.thread.join(5)


class Room:
    """One extracted generation: the multidata and each slot's seed."""

    def __init__(self, zip_path, work, ids):
        self.dir = pathlib.Path(work)
        self.dir.mkdir(parents=True, exist_ok=True)
        zipfile.ZipFile(zip_path).extractall(self.dir)
        self.multidata = next(self.dir.glob("*.archipelago"))
        self.seeds = {}
        for path in self.dir.glob("*.ship2ship.json"):
            slot = re.match(r".*_P\d+_(.+)\.ship2ship\.json", path.name).group(1)
            self.seeds[slot] = json.loads(path.read_text())
        self.ids = ids
        any_seed = next(iter(self.seeds.values()))
        self.seed_name = any_seed["archipelago"]["seedName"]

    def location_name(self, game, check):
        return check + TAGS[game]

    def other_checks(self, slot, to_player=None):
        """The checks of `slot` that hold another player's item: (AP location name, the item's AP name)."""
        out = []
        for other in self.seeds[slot]["archipelago"]["otherPlayersItems"]:
            if to_player is None or other["player"] == to_player:
                out.append((self.location_name(other["game"], other["check"]), other["item"]))
        return [o for o in out if o[0] in self.ids["locations"]]

    def placements(self, slot):
        """Every check of `slot` as the game's seed placed it: AP location name -> {"game", "name"} for an item of this
        slot (the item's own game and native name), or None for another player's item."""
        seed = self.seeds[slot]
        placed = {}
        for game in ("oot", "mm"):
            for check, item in seed[game]["placements"].items():
                placed[self.location_name(game, check)] = {"game": game, "name": item}
        for entry in seed["foreign"]:
            if not entry.get("ap"):
                placed[self.location_name(entry["checkGame"], entry["checkName"])] = {
                    "game": entry["itemGame"], "name": entry["itemName"]}
        for other in seed["archipelago"]["otherPlayersItems"]:
            placed[self.location_name(other["game"], other["check"])] = None
        return {name: item for name, item in placed.items() if name in self.ids["locations"]}

    def own_checks(self, slot):
        seed = self.seeds[slot]
        others = {self.location_name(o["game"], o["check"]) for o in seed["archipelago"]["otherPlayersItems"]}
        names = [self.location_name(g, c) for g in ("oot", "mm") for c in seed[g]["placements"]]
        return [n for n in names if n in self.ids["locations"] and n not in others]


def new_harness(exe, room, slot, port, work, tag, **kw):
    state = pathlib.Path(work) / f"{slot}-{tag}.state.json"
    return Harness(exe, slot, room.seed_name, f"ws://127.0.0.1:{port}", state, pathlib.Path(work) / "cache", **kw), state


def stripped(names):
    return sorted(re.sub(r" \((OoT|MM)\)$", "", n) for n in names)


def test_two_slots(args, ids, check, work):
    room = Room(args.two, work / "two", ids)
    server = Server(args.python, args.ap_core, room.multidata, args.port, work / "two-server.log")
    started = []
    try:
        server.start()
        one, _ = new_harness(args.harness, room, "One", args.port, work, "a")
        two, two_state = new_harness(args.harness, room, "Two", args.port, work, "a")
        started += [one, two]
        two_view = Observer(args.port, "Two", "Ship2Ship", ids)
        one_view = Observer(args.port, "One", "Ship2Ship", ids)

        check("both clients connect", wait_until(lambda: one.phase() == PHASE_CONNECTED and two.phase() == PHASE_CONNECTED))
        check("a fresh file with nothing found grants nothing", one.granted() == [] and two.granted() == [])

        to_two = room.other_checks("One", "Two")
        one_own = room.own_checks("One")
        opened = to_two[:5]
        one.send("open " + "|".join([o[0] for o in opened] + one_own[:3]))
        want = stripped(o[1] for o in opened)
        got = wait_until(lambda: len(two.granted()) >= len(want) and two.granted())
        check("slot Two receives the 5 items One's checks held, once each", got and stripped(got) == want,
              f"want {want} got {got}")
        check("the server delivered the same list to Two's observer", stripped(two_view.names()) == want,
              f"{two_view.names()}")
        check("the received count is saved with the grants", two.dump()["game"]["receivedIndex"] == 5)
        check("One's own checks sent: nothing comes back to One", one.granted() == [])
        sent_known = wait_until(lambda: one.dump()["status"]["checksKnown"] >= 8)
        check("One knows 8 checks are on the server (5 sent to Two, 3 own)", sent_known)
        check("Two got toasts naming the items and One", any("from One" in t for t in two.dump()["game"]["toasts"]),
              str(two.dump()["game"]["toasts"][:2]))

        # a reconnect of Two grants nothing twice; new checks of One still arrive
        two.send("disconnect")
        check("Two disconnects", wait_until(lambda: two.phase() == 0))
        one.send("open " + "|".join(o[0] for o in to_two[5:7]))
        time.sleep(1)
        check("while Two is away nothing is granted", len(two.granted()) == 5)
        two.send("connect")
        check("Two reconnects", wait_until(lambda: two.phase() == PHASE_CONNECTED))
        want7 = stripped(o[1] for o in to_two[:7])
        got = wait_until(lambda: len(two.granted()) >= 7 and two.granted())
        time.sleep(1.5)
        got = two.granted()
        check("after the reconnect Two holds exactly the 7 items, none twice", stripped(got) == want7, f"{got}")
        check("the count is 7", two.dump()["game"]["receivedIndex"] == 7)

        # not ready (the games cannot take the work): items wait, then arrive
        two.send("ready 0")
        one.send("open " + "|".join(o[0] for o in to_two[7:9]))
        waiting = wait_until(lambda: two.dump()["status"]["itemsWaiting"] == 2)
        check("with the games not ready two items wait and none is given", waiting and len(two.granted()) == 7)
        two.send("ready 1")
        wait_until(lambda: len(two.granted()) == 9)
        check("when the games are ready they are given", len(two.granted()) == 9 and
              stripped(two.granted()) == stripped(o[1] for o in to_two[:9]))

        # a grant the game cannot make is not counted and is tried again
        two.send("failgrants 1")
        one.send("open " + to_two[9][0])
        time.sleep(1.5)
        check("a failed grant leaves the count where it was", two.dump()["game"]["receivedIndex"] == 9)
        two.send("failgrants 0")
        wait_until(lambda: len(two.granted()) == 10)
        check("and is given once the game can", len(two.granted()) == 10 and two.dump()["game"]["receivedIndex"] == 10)

        # a restart of the game: same save, new process
        two.quit()
        started.remove(two)
        two, _ = new_harness(args.harness, room, "Two", args.port, work, "a")  # same state file name: same save
        started.append(two)
        check("Two reconnects after a restart", wait_until(lambda: two.phase() == PHASE_CONNECTED))
        time.sleep(1.5)
        check("a restart grants nothing again", len(two.granted()) == 10 and two.dump()["game"]["receivedIndex"] == 10)
        one.send("open " + to_two[10][0])
        wait_until(lambda: len(two.granted()) == 11)
        check("and the next new item arrives once", len(two.granted()) == 11)

        # the server restarts (its savefile keeps the room)
        server.stop()
        time.sleep(1)
        server.start()
        check("both clients reconnect after the server restarts",
              wait_until(lambda: one.phase() == PHASE_CONNECTED and two.phase() == PHASE_CONNECTED, 60))
        one.send("open " + to_two[11][0])
        wait_until(lambda: len(two.granted()) == 12)
        time.sleep(1.5)
        check("after a server restart nothing is granted twice", len(two.granted()) == 12 and
              stripped(two.granted()) == stripped(o[1] for o in to_two[:12]), str(stripped(two.granted())))
        check("the observer's list is the one Two holds", stripped(two_view.names()) == stripped(two.granted()))

        # the other direction
        to_one = room.other_checks("Two", "One")
        two.send("open " + "|".join(o[0] for o in to_one[:3]))
        wait_until(lambda: len(one.granted()) == 3)
        check("slot One receives what Two's checks held", stripped(one.granted()) == stripped(o[1] for o in to_one[:3]))
        check("One's observer agrees", stripped(one_view.names()) == stripped(one.granted()))

        # the goal
        check("no goal yet", "completed their goal" not in server.text())
        one.send("goal 1")
        check("the goal reaches the server", wait_until(lambda: "completed their goal" in server.text(), 15))

        one_view.close()
        two_view.close()
    finally:
        for h in started:
            h.quit()
        server.stop()

    # a harness for the wrong room, the wrong slot and the wrong password never syncs
    server = Server(args.python, args.ap_core, room.multidata, args.port, work / "two-server-b.log")
    try:
        server.start()
        wrong, _ = new_harness(args.harness, room, "One", args.port, work, "wrongroom")
        wrong.quit()
        bad = Harness(args.harness, "One", "not-this-room", f"ws://127.0.0.1:{args.port}",
                      work / "wrongroom.state.json", work / "cache")
        check("a file made for another room is refused", wait_until(lambda: bad.phase() == PHASE_WRONG_ROOM),
              str(bad.dump()["status"]))
        bad.send("open " + room.own_checks("One")[0])
        time.sleep(1)
        check("and sends and grants nothing", "sent " not in "\n".join(bad.log_lines))
        bad.quit()
        nobody = Harness(args.harness, "Nobody", room.seed_name, f"ws://127.0.0.1:{args.port}",
                         work / "nobody.state.json", work / "cache")
        check("a slot that is not in the room is refused", wait_until(lambda: nobody.phase() == PHASE_REFUSED),
              str(nobody.dump()["status"]))
        nobody.quit()
    finally:
        server.stop()


def test_catch_up(args, ids, check, work):
    """A second save of a slot catches up with what the first one opened.

    Save A opens some checks that hold its own items and some that hold another player's, then stops. Save B, a fresh
    save of the same slot (the same file on another machine), connects: every check A opened is marked obtained in B,
    the items of this slot among them are given once, another player's are only marked, and nothing is sent again. The
    other direction, a reconnect, a restart and a game that cannot take the catch-up yet are checked too."""
    room = Room(args.two, work / "catchup", ids)
    placed = room.placements("One")
    placements_file = work / "catchup" / "One.placements.json"
    placements_file.write_text(json.dumps(placed))
    extra = ("--placements", str(placements_file))
    candidates = [name for name in room.own_checks("One") if placed.get(name)]
    foreign = [name for name, _ in room.other_checks("One")]
    held = lambda names: collections.Counter((placed[n]["game"], placed[n]["name"]) for n in names)
    given = lambda h: collections.Counter((c["game"], c["name"]) for c in h.dump()["game"]["caughtUp"])
    server = Server(args.python, args.ap_core, room.multidata, args.port, work / "catchup-server.log")
    started = []
    try:
        server.start()
        a, a_state = new_harness(args.harness, room, "One", args.port, work, "pc", extra=extra)
        started.append(a)
        check("the first save connects", wait_until(lambda: a.phase() == PHASE_CONNECTED))
        # A check the oracle can never reach is not a location of the world, and opening it sends nothing: keep the
        # candidates the server lists for the slot.
        view = Observer(args.port, "One", "Ship2Ship", ids)
        wait_until(lambda: view.location_names)
        own = [name for name in candidates if name in view.location_names]
        view_names = set(view.location_names)
        view.close()
        first_own, later_own = own[:6], own[6:9]
        away = [name for name in foreign if name in view_names][:4]
        check("nine of the candidates are locations of the world", len(own) >= 9, str(len(own)))
        a.send("open " + "|".join(first_own + away))
        check("the server holds the first save's 10 checks", wait_until(lambda: a.dump()["status"]["checksKnown"] >= 10))
        check("the first save has nothing to catch up on", a.dump()["game"]["caughtUp"] == [])
        a.quit()
        started.remove(a)

        b, b_state = new_harness(args.harness, room, "One", args.port, work, "deck", extra=extra)
        started.append(b)
        check("the second save connects", wait_until(lambda: b.phase() == PHASE_CONNECTED))
        check("it takes the checks it lacked", wait_until(lambda: len(b.dump()["game"]["obtained"]) >= 10))
        time.sleep(1.5)
        game = b.dump()["game"]
        check("it marks every check the first save opened, and no other", set(game["obtained"]) == set(first_own + away),
              str(sorted(game["obtained"])))
        check("it is given the first save's own items, each once", given(b) == held(first_own), str(given(b)))
        check("another player's items are only marked", not any(c["location"] in away for c in game["caughtUp"]))
        check("it says what it caught up on", any("Caught up" in t and "10 checks, 6 items" in t for t in game["toasts"]),
              str(game["toasts"]))
        check("it sends nothing the server holds", not any("sent " in line for line in b.log_lines), str(b.log_lines[-4:]))

        b.send("disconnect")
        check("it disconnects", wait_until(lambda: b.phase() == PHASE_OFF))
        b.send("connect")
        check("and reconnects", wait_until(lambda: b.phase() == PHASE_CONNECTED))
        time.sleep(1.5)
        check("a reconnect changes nothing", given(b) == held(first_own) and len(b.dump()["game"]["obtained"]) == 10)
        b.quit()
        started.remove(b)
        b, _ = new_harness(args.harness, room, "One", args.port, work, "deck", extra=extra)
        started.append(b)
        check("a restart reconnects", wait_until(lambda: b.phase() == PHASE_CONNECTED))
        time.sleep(1.5)
        check("a restart of the game changes nothing", given(b) == held(first_own) and
              len(b.dump()["game"]["obtained"]) == 10)

        b.send("open " + "|".join(later_own))
        check("the second save opens three more checks", wait_until(lambda: b.dump()["status"]["checksKnown"] >= 13))
        a, _ = new_harness(args.harness, room, "One", args.port, work, "pc", extra=extra)
        started.append(a)
        check("the first save comes back", wait_until(lambda: a.phase() == PHASE_CONNECTED))
        check("and takes the three", wait_until(lambda: len(a.dump()["game"]["caughtUp"]) >= 3))
        time.sleep(1.5)
        check("it is given those three items only, once", given(a) == held(later_own), str(given(a)))
        check("it holds all 13 checks", len(a.dump()["game"]["obtained"]) == 13)
        check("and sends nothing", not any("sent " in line for line in a.log_lines), str(a.log_lines[-4:]))
        check("the second save is given nothing it opened itself", given(b) == held(first_own))

        c, _ = new_harness(args.harness, room, "One", args.port, work, "late", extra=extra + ("--not-ready",))
        started.append(c)
        c.send("failcatchup 1")
        check("a save waiting on the game connects", wait_until(lambda: c.phase() == PHASE_CONNECTED))
        time.sleep(1.5)
        check("it takes nothing while the games are not ready", c.dump()["game"]["obtained"] == [])
        c.send("ready 1")
        time.sleep(2)
        check("and nothing while the game cannot take the catch-up",
              c.dump()["game"]["obtained"] == [] and given(c) == collections.Counter())
        c.send("failcatchup 0")
        check("it catches up once the game can", wait_until(lambda: len(c.dump()["game"]["obtained"]) >= 13))
        time.sleep(1.5)
        check("with each own item given once", given(c) == held(first_own + later_own), str(given(c)))
    finally:
        for h in started:
            h.quit()
        server.stop()


def test_console(args, ids, check, work):
    """The Archipelago console: what the server prints arrives rendered and coloured, "!" commands and chat reach the
    server, "/" commands answer from the client's own state."""
    room = Room(args.two, work / "console", ids)
    server = Server(args.python, args.ap_core, room.multidata, args.port, work / "console-server.log",
                    ("--hint_cost", "0"))
    started = []
    try:
        server.start()
        one, _ = new_harness(args.harness, room, "One", args.port, work, "console")
        two, _ = new_harness(args.harness, room, "Two", args.port, work, "console")
        started += [one, two]
        check("both clients connect", wait_until(lambda: one.phase() == PHASE_CONNECTED and
                                                  two.phase() == PHASE_CONNECTED))
        texts = one.console_texts()
        check("the console starts with its welcome line", texts and "/help" in texts[0], str(texts[:2]))
        check("it says the client connected as the slot", any(t.startswith("connected as One") for t in texts),
              str(texts))
        two.send("disconnect")
        check("it shows another player leaving", wait_until(lambda: one.console_has("Two (Team #1) has left")),
              str(one.console_texts()[-3:]))
        two.send("connect")
        check("and joining", wait_until(lambda: one.console_has("Two (Team #1) playing Ship2Ship has joined")),
              str(one.console_texts()[-3:]))
        check("both reconnect", wait_until(lambda: two.phase() == PHASE_CONNECTED))

        # chat from a second client appears in our log
        two.say("hello from two")
        line = wait_until(lambda: one.console_has("hello from two"))
        check("chat from another client appears in the log", line and line["text"].startswith("Two: hello from two"),
              str(one.console_texts()[-3:]))

        # an item hint is rendered with names resolved and coloured
        to_one = room.other_checks("Two", "One")
        item = to_one[0][1]
        one.say("!hint " + item)
        hint = wait_until(lambda: one.console_has("[Hint]:"))
        check("!hint returns a rendered Hint", hint and item in hint["text"] and "'s World" in hint["text"], str(hint))
        if hint:
            by_text = {span["text"]: span["color"] for span in hint["spans"]}
            check("the hint's item is coloured by its class", by_text.get(item) in ITEM_COLORS, str(by_text))
            check("our own slot in the hint is magenta", by_text.get("One") == COLOR_SELF, str(by_text))
            check("the hint's location is green", any(c == COLOR_LOCATION for c in by_text.values()), str(by_text))
        check("the typed command is echoed", any(t == "> !hint " + item for t in one.console_texts()))

        test_hints(args, room, check, one, two, to_one)

        # a server command's answer
        one.say("!remaining")
        answer = wait_until(lambda: one.console_has("emaining"))
        check("!remaining returns a CommandResult", answer is not None, str(one.console_texts()[-3:]))

        # items received are listed with their sender and place
        two.send("open " + "|".join(o[0] for o in to_one[:3]))
        wait_until(lambda: len(one.granted()) == 3)
        one.say("/received")
        listed = wait_until(lambda: one.console_has("3 received items"))
        check("/received counts the items", listed is not None, str(one.console_texts()[-5:]))
        texts = one.console_texts()
        names = [re.sub(r" \((OoT|MM)\)$", "", o[1]) for o in to_one[:3]]
        rows = [t for t in texts if re.match(r"\d+\. ", t) and " by Two" in t]
        check("each received item is listed with where it was found and who sent it",
              len(rows) == 3 and all(any(n in r for r in rows) for n in names) and all(" from " in r for r in rows),
              str(rows))
        one.say("/received " + names[0].split()[0])
        first = next(line for line in one.console() if re.match(r"1\. ", line["text"]))
        by_text = {span["text"]: span["color"] for span in first["spans"]}
        check("a received row colours the item by class, the place green and the sender yellow",
              any(c in ITEM_COLORS for t, c in by_text.items() if t.endswith(("(OoT)", "(MM)")))
              and by_text.get("Two") == COLOR_PLAYER and COLOR_LOCATION in by_text.values(), str(by_text))
        check("a filter narrows /received", wait_until(lambda: any(
            re.match(r"[12] received items, sorted by time:", t) for t in one.console_texts())))

        # missing and checked come from the client's own record of the slot
        mine = [o[0] for o in room.other_checks("One", "Two")[5:7]]
        one.send("open " + "|".join(mine))
        wait_until(lambda: one.dump()["status"]["checksKnown"] >= 2)
        one.say("/checked")
        done = wait_until(lambda: any(t.startswith("Checked locations (") for t in one.console_texts()))
        check("/checked lists the checks opened", done and all(m in one.console_texts() for m in mine),
              str(one.console_texts()[-6:]))
        one.say("/missing")
        wait_until(lambda: any(t.startswith("Missing locations (") for t in one.console_texts()))
        texts = one.console_texts()
        at = max(i for i, t in enumerate(texts) if t.startswith("Missing locations ("))
        check("/missing never lists a checked location", all(m not in texts[at:] for m in mine), texts[at])
        counts = [int(re.search(r"\((\d+)\)", t).group(1)) for t in (
            texts[at], [t for t in texts if t.startswith("Checked locations (")][-1])]
        check("checked and missing together are the slot's locations", sum(counts) > 100, str(counts))

        one.say("/items hookshot")
        check("/items lists this game's item names", wait_until(
            lambda: any("Hookshot" in t and not t.startswith(">") and "Item names" not in t
                        for t in one.console_texts())))
        one.say("/locations")
        check("/locations lists its location names", wait_until(
            lambda: any(t.startswith("Location names for Ship2Ship (") for t in one.console_texts())))

        one.say("/help")
        check("/help lists the commands", wait_until(lambda: one.console_has("/received")))
        one.say("/frobnicate")
        check("an unknown / command points at /help", wait_until(lambda: one.console_has("Unknown command /frobnicate")))

        one.say("/ready")
        check("/ready answers", wait_until(lambda: one.console_has("Readied up.")))

        # disconnected: only the connection commands work
        one.say("/disconnect")
        check("/disconnect disconnects", wait_until(lambda: one.phase() == PHASE_OFF))
        check("and says so", wait_until(lambda: one.console_has("Disconnected.")))
        one.say("hello nobody")
        check("chat while disconnected is refused with a hint", wait_until(lambda: one.console_has("Not connected")))
        one.say("/connect")
        check("/connect connects again", wait_until(lambda: one.phase() == PHASE_CONNECTED))
        one.say("/received")
        check("the received list survives a reconnect", wait_until(lambda: any(
            t.startswith("3 received items") for t in one.console_texts()[-12:])))

        # /clear empties the log
        one.say("/clear")
        wait_until(lambda: len(one.console_texts()) <= 1)
        check("/clear empties the console", len(one.console_texts()) <= 1, str(one.console_texts()))
    finally:
        for h in started:
            h.quit()
        server.stop()


def test_hints(args, room, check, one, two, to_one):
    """The server's hints reach the client's list (the hint tracker's data) and raise a notification each.

    One has already typed `!hint` for an item Two's world holds for it, so the list holds that hint (or those, when the
    item has several copies)."""
    tag = r" \((OoT|MM)\)$"
    item_name, item_location = re.sub(tag, "", to_one[0][1]), re.sub(tag, "", to_one[0][0])
    listed = wait_until(lambda: one.hints())
    check("a !hint reaches the client's hint list", bool(listed) and any(item_name in h["text"] for h in listed),
          str(listed))
    mine = [h for h in listed or [] if item_name in h["text"]]
    check("each entry names the item and our slot as its owner, and the world it is in unless that is ours",
          bool(mine) and all(h["receiverIsSelf"] and h["text"].startswith("Your " + item_name)
                             and (h["finderIsSelf"] != ("in Two's world" in h["text"])) for h in mine), str(mine))
    check("some of them are in Two's world", any(h["finder"] == "Two" and not h["finderIsSelf"] for h in mine), str(mine))
    check("and none is found yet", all(h["found"] is False for h in mine), str(mine))
    check("a new hint raises a notification that says where the item is",
          wait_until(lambda: any(t.startswith("Hint: Your " + item_name) and "in Two's world" in t
                                 for t in one.toasts())), str(one.toasts()))

    # a hint another player makes for an item of ours (we are the receiver) and one for an item of theirs (we find it)
    other_location = re.sub(tag, "", to_one[1][0])
    two.say("!hint_location " + to_one[1][0])
    check("a hint another player made for our item arrives too",
          wait_until(lambda: any(other_location in h["text"] for h in one.hints())), str(one.hints()))
    to_two = room.other_checks("One", "Two")
    one.say("!hint_location " + to_two[0][0])
    ours = wait_until(lambda: next((h for h in one.hints() if h["finderIsSelf"] and not h["receiverIsSelf"]), None))
    check("a hint for an item we hold for another player shows as ours to find", bool(ours), str(one.hints()))
    ours = ours or {}
    check("it reads \"<Player>'s <item> is at <our location>\"",
          ours.get("text", "").startswith("Two's ") and "'s world" not in ours.get("text", ""),
          str(ours))
    check("its notification names the other player",
          wait_until(lambda: any(t.startswith("Hint: Two's ") for t in one.toasts())), str(one.toasts()))

    # a hint already known is not new, and a found item turns its hint to found
    count = len(one.toasts())
    one.say("!hint " + to_one[0][1])
    time.sleep(1.5)
    check("asking again for known hints raises nothing", len(one.toasts()) == count, str(one.toasts()[count:]))
    two.send("open " + to_one[1][0])
    check("when the item is found its hint shows found",
          wait_until(lambda: any(other_location in h["text"] and h["found"] for h in one.hints())), str(one.hints()))
    check("found hints sort after the open ones", [h["found"] for h in one.hints()] ==
          sorted(h["found"] for h in one.hints()), str(one.hints()))

    # the list survives a reconnect, and the hints already known are not announced again
    before = len(one.hints())
    count = len(one.toasts())
    one.send("disconnect")
    wait_until(lambda: one.phase() == PHASE_OFF)
    one.send("connect")
    check("One reconnects", wait_until(lambda: one.phase() == PHASE_CONNECTED))
    check("the hints from before are listed again after the reconnect",
          wait_until(lambda: len(one.hints()) == before), f"{before} vs {len(one.hints())}")
    time.sleep(1.5)
    check("and are not announced again", len(one.toasts()) == count, str(one.toasts()[count:]))


def test_start_inventory(args, ids, check, work):
    room = Room(args.start_inventory, work / "start", ids)
    server = Server(args.python, args.ap_core, room.multidata, args.port, work / "start-server.log")
    started = []
    try:
        server.start()
        slot = next(iter(room.seeds))
        client, state = new_harness(args.harness, room, slot, args.port, work, "a")
        started.append(client)
        view = Observer(args.port, slot, "Ship2Ship", ids)
        check("the start inventory is granted on the first connect",
              wait_until(lambda: len(client.granted()) >= 2 and client.granted()), "")
        got = client.granted()
        check("it is exactly the two items the file asked for", stripped(got) == stripped(view.names()) and
              stripped(got) == ["Lens of Truth", "Progressive Hookshot"], str(got))
        check("no toast for start inventory items", client.dump()["game"]["toasts"] == [])
        check("the count is saved", client.dump()["game"]["receivedIndex"] == 2)
        client.quit()
        started.clear()
        client, _ = new_harness(args.harness, room, slot, args.port, work, "a")
        started.append(client)
        check("restarted, it reconnects", wait_until(lambda: client.phase() == PHASE_CONNECTED))
        time.sleep(1.5)
        check("the start inventory is granted once only", len(client.granted()) == 2)
        client.send("file 1")  # a new file of the same room: its own count starts at 0 and the list is asked for again
        check("a new file of the room gets the start inventory once", wait_until(lambda: len(client.granted()) == 2))
        view.close()
    finally:
        for h in started:
            h.quit()
        server.stop()


def test_mixed(args, ids, check, work):
    room = Room(args.mixed, work / "mixed", ids)
    server = Server(args.python, args.ap_core, room.multidata, args.port, work / "mixed-server.log")
    started = []
    try:
        server.start()
        slot = next(iter(room.seeds))
        client, _ = new_harness(args.harness, room, slot, args.port, work, "a")
        started.append(client)
        check("a Ship2Ship slot connects in a room with another game", wait_until(lambda: client.phase() == PHASE_CONNECTED))
        others = room.other_checks(slot)
        if others:
            client.send("open " + "|".join(o[0] for o in others[:4]))
            check("its checks that hold the other game's items reach the server",
                  wait_until(lambda: client.dump()["status"]["checksKnown"] >= 4))
            check("the server logged them", wait_until(lambda: f"{slot}" in server.text() and " sent " in server.text()))
        check("the room's data package for both games is cached",
              len(list((work / "cache").glob("*.json"))) >= 2)
    finally:
        for h in started:
            h.quit()
        server.stop()


def make_certificate(openssl, folder, name, address):
    """A self-signed certificate for the IP address `address` (and its key): (certificate path, key path)."""
    folder = pathlib.Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    cert, key = folder / f"{name}.pem", folder / f"{name}.key"
    subprocess.run([openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", str(key), "-out", str(cert),
                    "-days", "2", "-subj", f"/CN={name}", "-addext", f"subjectAltName=IP:{address}"],
                   check=True, capture_output=True)
    return cert, key


def test_wss(args, ids, check, work):
    """wss:// against MultiServer's own TLS support, with a throwaway certificate.

    wswrap does not verify the certificate of a loopback address (localhost, 127.0.0.1, ::1), so this proves the TLS
    handshake and the protocol over it, not the certificate check (test_wss_verification does)."""
    room = Room(args.start_inventory, work / "wss", ids)
    cert, key = make_certificate(args.openssl, work / "wss-certs", "loopback", "127.0.0.1")
    server = Server(args.python, args.ap_core, room.multidata, args.port, work / "wss-server.log",
                    ("--cert", str(cert), "--cert_key", str(key)))
    slot = next(iter(room.seeds))
    started = []
    try:
        server.start()
        trusting = Harness(args.harness, slot, room.seed_name, f"wss://127.0.0.1:{args.port}", work / "wss-a.json",
                           work / "cache", extra=("--cert-store", str(cert)))
        started.append(trusting)
        check("wss:// connects when the certificate is trusted", wait_until(lambda: trusting.phase() == PHASE_CONNECTED),
              str(trusting.dump()["status"]))
        check("and the start inventory arrives over it", wait_until(lambda: len(trusting.granted()) == 2))
        plain = Harness(args.harness, slot, room.seed_name, f"ws://127.0.0.1:{args.port}", work / "wss-c.json",
                        work / "cache")
        started.append(plain)
        time.sleep(4)
        check("plain ws:// to a TLS server does not connect", plain.phase() != PHASE_CONNECTED)
    finally:
        for h in started:
            h.quit()
        server.stop()


def test_wss_verification(args, ids, check, work):
    """The certificate checks of a wss:// connection to a server that is not "localhost".

    The server is bound to 127.0.0.2, which wswrap does not treat as this machine, so the real client verifies the chain
    and the host exactly as it does for archipelago.gg. Three servers: a certificate for 127.0.0.2 that the client has
    been given, one it has not been given, and a trusted certificate that is for another address."""
    room = Room(args.start_inventory, work / "wss-verify", ids)
    slot = next(iter(room.seeds))
    address, other_address = "127.0.0.2", "127.0.0.3"
    cases = (
        ("a certificate the client trusts and that is for the address", address, True, PHASE_CONNECTED, None),
        ("a certificate nothing trusts", address, False, None, "self-signed certificate"),
        ("a trusted certificate that is for another address", other_address, True, None, "it is not for " + address),
    )
    for index, (name, certificate_address, trusted, wanted_phase, wanted_reason) in enumerate(cases):
        cert, key = make_certificate(args.openssl, work / "wss-certs", f"verify-{index}", certificate_address)
        server = Server(args.python, args.ap_core, room.multidata, args.port, work / f"wss-verify-{index}.log",
                        ("--cert", str(cert), "--cert_key", str(key)), host=address)
        extra = ("--cert-store", str(cert)) if trusted else ()
        client = None
        try:
            server.start()
            client = Harness(args.harness, slot, room.seed_name, f"wss://{address}:{args.port}",
                             work / f"wss-verify-{index}.json", work / "cache", extra=extra)
            if wanted_phase is not None:
                check(f"connects with {name}", wait_until(lambda: client.phase() == wanted_phase),
                      str(client.dump()["status"]))
                continue
            shown = wait_until(lambda: wanted_reason in client.dump()["status"]["text"], 20)
            check(f"is refused with {name}, and the status says why", shown, str(client.dump()["status"]))
            check("and the certificate message is in the console",
                  client.console_has("certificate could not be verified"))
            check("and it stops there, without a plain ws:// retry", client.phase() == PHASE_REFUSED)
        finally:
            if client:
                client.quit()
            server.stop()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ap-core", required=True)
    parser.add_argument("--harness", required=True)
    parser.add_argument("--ids", required=True)
    parser.add_argument("--work", required=True)
    parser.add_argument("--two", help="the zip of two Ship2Ship slots, slots One and Two")
    parser.add_argument("--start-inventory", help="the zip of one slot whose start inventory is Lens of Truth and the "
                                                  "Progressive Hookshot")
    parser.add_argument("--mixed")
    parser.add_argument("--wss", action="store_true",
                        help="also run the wss:// suites (they need --start-inventory); certificates are made with openssl")
    parser.add_argument("--openssl", default="openssl")
    parser.add_argument("--port", type=int, default=38299)
    parser.add_argument("--python", default=sys.executable)
    args = parser.parse_args()
    ids = json.loads(pathlib.Path(args.ids).read_text())
    # The server runs from the Archipelago folder, so every path handed to it (multidata, certificates) must be absolute.
    work = pathlib.Path(args.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    check = Check()
    suites = []
    if args.two:
        suites.append(("two Ship2Ship slots", test_two_slots))
        suites.append(("catch up", test_catch_up))
        suites.append(("console", test_console))
    if args.start_inventory:
        suites.append(("start inventory", test_start_inventory))
    if args.mixed:
        suites.append(("Ship2Ship with another game", test_mixed))
    if args.wss and args.start_inventory:
        suites.append(("wss://", test_wss))
        suites.append(("wss:// certificate checks", test_wss_verification))
    for name, suite in suites:
        print(f"== {name}", flush=True)
        try:
            suite(args, ids, check, work)
        except Exception as error:  # a crashed suite is a failure, never a pass
            check(f"{name}: ran to the end", False, repr(error))
    failed = check.failed()
    print(f"{len(check.results) - len(failed)} of {len(check.results)} checks passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
