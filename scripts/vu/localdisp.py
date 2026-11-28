# localdisp.py <gen dir> <out dir> : VU1 generated code with local dispatch. A JR/JALR whose target is a label of the same function
# goes there directly (as a branch would) instead of leaving the function and coming back through vu::interpret and the program table.
# The vector shadows are read again from the registers first (the exit paths flush some registers before the jump).
import pathlib, re, sys

src, dst = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
dst.mkdir(parents=True, exist_ok=True)
fn_re = re.compile(r'^(PS2_VU_BODY )?void vu1_[0-9A-F]+(_b)?\(')
total_fn = total_local = total_cases = 0
for f in sorted(src.glob('*.cpp')):
    lines = f.read_text().split('\n')
    out = []
    i = 0
    while i < len(lines):
        line = lines[i]
        if not fn_re.match(line):
            out.append(line)
            i += 1
            continue
        # one function: up to the closing brace at column 0
        j = i
        while lines[j] != '}':
            j += 1
        body = lines[i:j + 1]
        total_fn += 1
        shadows = []
        labels = []
        for b in body:
            m = re.match(r'^    v4u (n\w+) = (vshadow\w*\([^;]*\));$', b)
            if m:
                shadows.append((m.group(1), m.group(2)))
            m = re.match(r'^L_([0-9A-F]{4}): ', b)
            if m:
                labels.append(m.group(1))
        k = next((n for n, b in enumerate(body) if b == 'dispatch:'), None)
        full_flags = any(b.strip() == 'FlagPipeV fl;' for b in body)  # functions that keep every flag the way the interpreter does
        if k is not None and labels and full_flags:
            total_local += 1
            total_cases += len(labels)
            block = ['dispatch:', '    if (!ps2_vu_local_mode) goto away;', '    switch (jpc) {']
            for lb in labels:
                block.append(f'    case 0x{lb}u:')
            block.append('        goto local_dispatch;')
            block.append('    default:')
            block.append('        goto away;')
            block.append('    }')
            block.append('local_dispatch:')
            fl_calls = ' '.join(re.findall(r'fl\.\w+\(r\);', body[k + 1]))
            block.append(f'    {fl_calls} fl.start(r);  // as the exit and the next entry do')
            for name, expr in shadows:
                block.append(f'    {name} = {expr};')
            block.append('    switch (jpc) {')
            for lb in labels:
                block.append(f'    case 0x{lb}u: goto L_{lb};')
            block.append('    default: break;')
            block.append('    }')
            block.append('away:')
            body = body[:k] + block + body[k + 1:]
        out.extend(body)
        i = j + 1
    (dst / f.name).write_text('\n'.join(out))
print(f'functions {total_fn}, with local dispatch {total_local}, cases {total_cases}')
