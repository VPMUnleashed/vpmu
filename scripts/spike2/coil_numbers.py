"""The manual's coil numbers of a Spike 2 set, by name, as src/wpc/spike2.c keeps them for the set's
older versions whose program has no table of them (spike2_coilNumbers; see the README's "Older
versions"). Reads the set's device table through spike2boot --list (nothing runs), so it works
from the set alone, and prints the C rows to paste.

    py -3 -I coil_numbers.py <spike2boot.exe> <parent set: zip or folder> <game folder> [<older set> ...]

<game folder> is the one the title's entry in spike2.c names ("batman"). Each older set given (its
zip or folder, run with the same game folder) is checked against the rows: which coils take a
number by name, which keep their own, which are left without one.
"""
import os, re, subprocess, sys

COIL = re.compile(r'^coil +(\d+)  (.*?) +node (\d+) output (\d+)$', re.M)


def listing(boot, path, folder):
    r = subprocess.run([boot, '--set', path, '--folder', folder, '--list', '--seconds', '0'],
                       capture_output=True, text=True, errors='replace')
    if r.returncode:
        sys.exit('%s: spike2boot exit %d\n%s' % (path, r.returncode, r.stderr[-2000:]))
    table = re.search(r"the manual's numbers for coils (yes|no)", r.stdout)
    coils = [(int(n), name, int(node), int(out)) for n, name, node, out in COIL.findall(r.stdout)]
    return (table and table.group(1) == 'yes'), coils


def c_string(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    boot, parent, folder, older = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
    name = os.path.splitext(os.path.basename(parent.rstrip('/\\')))[0]
    has_table, coils = listing(boot, parent, folder)
    if not has_table:
        sys.exit('%s: its program has no table of the manual\'s coil numbers either' % name)
    numbered = sorted((c for c in coils if c[0]), key=lambda c: (c[0], c[2], c[3]))
    skipped = [c[1] for c in coils if not c[0]]
    print('/* %s: %d coils (spike2boot --list)%s */' % (name, len(numbered), '; without a number: ' + ', '.join(skipped) if skipped else ''))
    print('static const spike2_coil_number spike2_coils_%s[] = {' % name)
    line = ' '
    for n, cname, _, _ in numbered:
        item = ' { %s, %d },' % (c_string(cname), n)
        if len(line) + len(item) > 100:
            print(line)
            line = ' '
        line += item
    print(line.rstrip(','))
    print('};')
    print('  { "%s", spike2_coils_%s, sizeof(spike2_coils_%s) / sizeof(spike2_coils_%s[0]) },' % (name, name, name, name))

    for path in older:
        oname = os.path.splitext(os.path.basename(path.rstrip('/\\')))[0]
        o_table, o_coils = listing(boot, path, folder)
        print('\n# %s: %s' % (oname, 'has its own table: the rows do not apply' if o_table else 'no table of its own'))
        if o_table:
            continue
        taken = [False] * len(numbered)
        result = []
        for n, cname, node, out in o_coils:
            k = next((i for i, c in enumerate(numbered) if not taken[i] and c[1].upper() == cname.upper()), None)
            if k is not None:
                taken[k] = True
                p = numbered[k]
                where = '' if (p[2], p[3]) == (node, out) else '  (node %d output %d in %s: here node %d output %d)' % (p[2], p[3], name, node, out)
                result.append((cname, n, p[0], 'by name' + where))
            else:
                result.append((cname, n, None, None))
        for cname, own, new, how in result:
            if new is None:
                keeps = own and sum(1 for r in result if (r[2] if r[2] is not None else r[1]) == own) == 1
                print('#   %-32s %3d -> %s' % (cname, own, '%d (its own)' % own if keeps else '0 (none: to report)'))
            else:
                print('#   %-32s %3d -> %d %s' % (cname, own, new, how))
        for i, c in enumerate(numbered):
            if not taken[i]:
                print('#   (%s only: %s %d)' % (name, c[1], c[0]))


if __name__ == '__main__':
    main()
