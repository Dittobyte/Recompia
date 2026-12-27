"""Every one-player check in one run, since starting takes most of it. The meal comes first: it needs a world without the move."""
import abilities
import meal_move
import quest_trace


def run(run):
    for part in (meal_move, abilities, quest_trace):
        part.run(run)
    return {}
