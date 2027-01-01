"""Where the test tools find things. rig/setup.sh builds what is under rig/."""
import os
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RIG = os.environ.get('GPSP64_RIG', f'{ROOT}/rig')
HOST = f'{RIG}/parallel-n64/lrhost'                                     # runs a libretro core without a window
EMULATOR = f'{RIG}/parallel-n64/parallel_n64_libretro.so'               # patched: CPU caches, costs, late RSP and RDP
MGBA = f'{RIG}/mgba-shots'                                              # optional: pictures from mGBA to compare with
GAMES = os.environ.get('GPSP64_GAMES', f'{ROOT}/build/hb/games')         # what the paths in build/hb/list.txt start from
