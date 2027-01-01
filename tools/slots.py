"""Fill the delay slots in clang's MIPS output (see hilo.py for why clang does not do it).

A jump's slot gets an instruction from in front of the jump that nothing in between depends on; failing that, the first
instruction at the place it jumps to, with the jump aimed behind it (for a condition: as a "likely" branch, which skips
its slot when it is not taken).
"""
import re

LOADS = {'lw': 4, 'lh': 2, 'lhu': 2, 'lb': 1, 'lbu': 1}
STORES = {'sw': 4, 'sh': 2, 'sb': 1}
PLAIN = set('addiu lui or sll addu andi ori move srl sltu subu sltiu and sra xori srlv sllv xor negu slt not srav slti nor'.split())
LIKELY = {'beq': 'beql', 'bne': 'bnel', 'beqz': 'beqzl', 'bnez': 'bnezl', 'bltz': 'bltzl', 'bgez': 'bgezl', 'blez': 'blezl', 'bgtz': 'bgtzl'}
JUMPS = set(LIKELY) | {'j', 'b', 'jr', 'jal', 'jalr'}
REG = re.compile(r'\$(?:[0-9]+|zero|at|sp|fp|ra|gp)\b')
STACK = re.compile(r'(-?[0-9]+)\(\$sp\)$')


class Insn:
    def __init__(self, line, wall=False):
        self.line = line
        self.op, *rest = line.split(None, 1)
        rest = rest[0] if rest else ''
        self.args = [a.strip() for a in rest.split(',')] if rest else []
        self.writes, self.reads, self.where = set(), set(REG.findall(rest)), None
        if wall:
            self.kind = 'wall'
        elif self.op in PLAIN or self.op in LOADS:
            self.kind = 'load' if self.op in LOADS else 'plain'
            self.writes = set(REG.findall(self.args[0]))
            self.reads = set(REG.findall(','.join(self.args[1:])))
        elif self.op in STORES:
            self.kind = 'store'
        elif self.op in JUMPS:
            self.kind = 'jump'
            if self.op in ('jal', 'jalr'):
                self.writes = {'$ra'}
        else:
            self.kind = 'wall'                          # nothing moves this, or moves past it
        if self.kind in ('load', 'store'):
            m = STACK.match(self.args[1])
            if m:
                self.where = int(m[1]), {**LOADS, **STORES}[self.op]
        self.reads.discard('$zero')
        self.writes.discard('$zero')

    def memory_clash(self, other):
        if self.kind not in ('load', 'store') or other.kind not in ('load', 'store'):
            return False
        if not self.where or not other.where:
            return True                                 # even two loads: they could be device registers
        return 'store' in (self.kind, other.kind) and \
            self.where[0] < sum(other.where) and other.where[0] < sum(self.where)

    def clash(self, other):
        return self.writes & (other.writes | other.reads) or self.reads & other.writes or self.memory_clash(other)


def fill(lines):
    items = []                                          # instructions, and strings for labels and directives
    by_hand = False
    for line in lines:
        if '#APP' in line or '#NO_APP' in line:
            by_hand = '#NO_APP' not in line
            items.append('')
            continue
        s = line.split('#')[0].rstrip()
        if not s.strip():
            continue
        if s.strip().endswith(':') or s.strip().startswith('.') or not s[0].isspace():
            items.append(s)
        else:
            items.append(Insn(s, by_hand))
    out, front = [], 0
    for item in items:
        out.append(item)
        if type(item) is str or item.op != 'nop' or item.kind != 'wall' or len(out) < 3:
            continue
        jump = out[-2]
        if type(jump) is str or jump.kind != 'jump':
            continue
        best, passed = None, [jump]
        for q in range(len(out) - 3, max(len(out) - 12, 0), -1):
            x, before = out[q], out[q - 1]
            if type(x) is str or x.kind in ('wall', 'jump') or type(before) is not str and before.kind == 'jump':
                break
            if (best is None or x.kind != 'load') and not any(x.clash(y) for y in passed):
                best = q
                if x.kind != 'load':
                    break
            passed.append(x)
        if best is not None:
            out[-1] = out.pop(best)
            front += 1
    # what is left: from the target
    first = {}                                          # label -> index of the first instruction there
    waiting = []
    for i, item in enumerate(out):
        if type(item) is str:
            if item.endswith(':'):
                waiting.append(item[:-1].strip())
            elif item and not item.strip().startswith(('.set', '.p2align', '.type', '.globl', '.ent')):
                waiting = []
        else:
            for name in waiting:
                first[name] = i
            waiting = []
    behind, target, empty = set(), 0, 0
    for i in range(1, len(out)):
        jump, slot = out[i - 1], out[i]
        if type(jump) is str or type(slot) is str or jump.kind != 'jump' or slot.op != 'nop':
            continue
        name = jump.args[-1] if jump.args else ''
        t = first.get(name)
        if jump.op in ('jal', 'jalr', 'jr') or t is None or out[t].kind not in ('plain', 'load', 'store'):
            empty += 1
            continue
        op = LIKELY.get(jump.op, jump.op)
        out[i - 1] = Insn('\t' + op + '\t' + ', '.join(jump.args[:-1] + [f'$behind_{t}']))
        out[i - 1].kind = 'jump'
        out[i] = Insn(out[t].line)
        behind.add(t)
        target += 1
    text = []
    for i, item in enumerate(out):
        text.append(item if type(item) is str else item.line)
        if i in behind:
            text.append(f'$behind_{i}:')
    return text, (front, target, empty)
