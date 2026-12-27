"""A trip that starts while a talk shows a card (crashed the client before the fix). The seed's own first talk opens the card about
10 s after the join; the pause lets that talk begin before the trip does. Then the way home, with its welcome scene."""
import time

from common import check


def trip(run, p, area, press=False, seconds=90):
    run.server.console(f"travel {area}")
    t = time.time()
    while time.time() - t < seconds:
        assert p.running(), "the client died"
        time.sleep(.5)
        try:
            a, b = run.server.call("status"), p.status()
        except Exception:
            continue   # nobody answers for a moment while the area changes
        if a["area"] == b["area"] == area and a["stage_up"] and b["stage_up"] and b["placed"]:
            arrived = round(time.time() - t, 1)
            time.sleep(4)
            assert p.running(), "the client died after the arrival"
            return arrived
        if press:
            p.press("A")
    raise AssertionError(f"the player did not arrive in area {area}")


def run(run):
    p = run.players[0]
    time.sleep(.8)

    def with_card():
        arrived = trip(run, p, 2)
        log = p.read_log()
        for line in ("talk ended (done) under command 0x25", "the figure of a card is asked to go"):
            assert line in log, f"the card was not up, so this run says nothing: no '{line}'"
        assert "VIOLATION" not in log and "still here" not in log, "a wall report, or the figure stayed"
        return {"arrived": arrived}
    check(run, "trip while a card is up", with_card)
    check(run, "way home", lambda: {"arrived": trip(run, p, 1, press=True, seconds=150),
                                    "wall lines": [x[x.find("VIOLATION") - 11:][:200] for x in p.read_log().splitlines() if "-wall VIOLATION" in x]})
    return {}
