#!/usr/bin/env python3
"""Summarise a macOS `sample` call tree: busy time per thread, and wall time per simulation task."""
import argparse
import collections
import re

LINE = re.compile(r'^(?P<pad>[ +!:|]*)(?P<count>\d+) (?P<name>.*)$')
IDLE = re.compile(r'cvwait|semaphore_wait|workq_kernreturn|semwait|mach_msg|mutexwait|swtch_pri|WaitForNewTask|'
                  r'kevent|__select|usleep|start_wqthread')
TASK = re.compile(r'CTickTask_\w+|CSimplifiedTickTask<\(anonymous namespace\)::CTickTask_\w+')


def parse(path):
    threads, current = [], None
    with open(path, errors='replace') as f:
        for line in f:
            if line.startswith('Total number in stack'):
                break
            m = LINE.match(line.rstrip('\n'))
            if not m:
                continue
            depth, count, name = len(m['pad']), int(m['count']), m['name'].strip()
            if name.startswith('Thread_'):
                current = [name, count, []]
                threads.append(current)
            elif current:
                current[2].append((depth, count, name))
    return threads


def self_counts(rows):
    """Yield (name, self samples, ancestor names) using the indentation tree."""
    stack = []
    children = [0] * len(rows)
    parents = [None] * len(rows)
    for i, (depth, count, _) in enumerate(rows):
        while stack and rows[stack[-1]][0] >= depth:
            stack.pop()
        if stack:
            children[stack[-1]] += count
            parents[i] = stack[-1]
        stack.append(i)
    for i, (_, count, name) in enumerate(rows):
        own = count - children[i]
        if own > 0:
            chain, p = [], parents[i]
            while p is not None:
                chain.append(rows[p][2])
                p = parents[p]
            yield name, own, chain


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('file')
    p.add_argument('-n', type=int, default=30)
    o = p.parse_args()
    clean = lambda s: re.sub(r'\s+\(in .*', '', s)
    hot = collections.Counter()
    print('busy%  thread')
    for title, total, rows in parse(o.file):
        busy, tasks = 0, collections.Counter()
        session = any('ExecuteTickTask' in r[2] for r in rows)
        inclusive = collections.Counter()
        for name, own, chain in self_counts(rows):
            if not IDLE.search(name):
                busy += own
                hot[clean(name)] += own
            if session:
                where = next((m[0].split('::')[-1] for c in reversed(chain + [name]) if (m := TASK.search(c))), None)
                if where is None:
                    where = next((clean(c) for c in reversed(chain) if 'InternalExecute' in c), '(outside commands)')
                tasks[where, 'idle' if IDLE.search(name) else 'busy'] += own
                inclusive[where] += own
        if busy > total * .01:
            print(f'{100 * busy / total:5.1f}  {title[:70]}')
        if session:
            print('\nsimulation thread, share of wall time (own work / waiting for workers)')
            for task, n in inclusive.most_common(o.n):
                print(f'  {100 * n / total:5.1f}%  {100 * tasks[task, "busy"] / total:5.1f} / {100 * tasks[task, "idle"] / total:5.1f}  {task[:90]}')
            print()
    everything = sum(hot.values())
    print('\nself time over all threads')
    for name, n in hot.most_common(o.n):
        print(f'  {100 * n / everything:5.1f}%  {name[:150]}')


if __name__ == '__main__':
    main()
