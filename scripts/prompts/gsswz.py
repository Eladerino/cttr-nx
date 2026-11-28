# PS2 GS swizzle helpers, ported from runtime/src/gs/gs.cpp build_tables().
# Textures stored "pre-swizzled": index data laid out as a PSMCT32 upload that the GS then reads as PSMT8/PSMT4.
kBlock32 = [[0,1,4,5,16,17,20,21],[2,3,6,7,18,19,22,23],[8,9,12,13,24,25,28,29],[10,11,14,15,26,27,30,31]]
kColumn32 = [[0,1,4,5,8,9,12,13],[2,3,6,7,10,11,14,15]]
kBlock16 = [[0,2,8,10],[1,3,9,11],[4,6,12,14],[5,7,13,15],[16,18,24,26],[17,19,25,27],[20,22,28,30],[21,23,29,31]]
kColumnWord = [[[0,1,4,5,8,9,12,13],[2,3,6,7,10,11,14,15]],[[8,9,12,13,0,1,4,5],[10,11,14,15,2,3,6,7]]]

off32 = [[0]*64 for _ in range(32)]
for y in range(32):
    for x in range(64):
        off32[y][x] = kBlock32[y//8][x//8]*256 + ((y&7)//2)*64 + kColumn32[y&1][x&7]*4
off8 = [[0]*128 for _ in range(64)]
for y in range(64):
    for x in range(128):
        block = kBlock32[(y//16)&3][(x//16)&7]
        wx, wy = x % 16, y % 16
        column = wy // 4; wy %= 4
        table = (wy & 2) >> 1
        byte = ((wx & 8) >> 2) + ((wy & 2) >> 1)
        table ^= (y // 4) & 1
        off8[y][x] = block*256 + column*64 + kColumnWord[table][wy&1][wx&7]*4 + byte
off4 = [[0]*128 for _ in range(128)]
for y in range(128):
    for x in range(128):
        block = kBlock16[(y//16)&7][(x//32)&3]
        wx, wy = x % 32, y % 16
        column = wy // 4; wy %= 4
        shift = (wx & 0x18) + ((wy & 2) << 1)
        nibble = shift // 4
        table = ((wy & 2) >> 1) ^ (column & 1)
        off4[y][x] = (column*64 + block*256 + kColumnWord[table][wy&1][wx&7]*4)*2 + nibble

def _pages(w, pw): return max(1, (w + pw - 1) // pw)

def a32(x, y, w32):
    return ((x//64) + (y//32)*_pages(w32, 64))*8192 + off32[y%32][x%64]
def a8(x, y, w):
    return ((x//128) + (y//64)*_pages(w, 128))*8192 + off8[y%64][x%128]
def a4(x, y, w):  # nibble address
    return ((x//128) + (y//128)*_pages(w, 128))*16384 + off4[y%128][x%128]

def ct32_dims(w, h, bpp):
    # how a w x h indexed texture is laid out as a CT32 upload (same byte count)
    if bpp == 8: return w // 2, h // 2
    return w // 2, h // 4

def unswizzle(data, w, h, bpp):
    """data = stored bytes (CT32 linear order). returns linear index list w*h."""
    w32, h32 = ct32_dims(w, h, bpp)
    mem = bytearray(max(8192 * 64, len(data) * 4))
    for y in range(h32):
        for x in range(w32):
            i = (y * w32 + x) * 4
            a = a32(x, y, w32)
            mem[a:a+4] = data[i:i+4]
    out = []
    if bpp == 8:
        for y in range(h):
            for x in range(w): out.append(mem[a8(x, y, w)])
    else:
        for y in range(h):
            for x in range(w):
                n = a4(x, y, w); b = mem[n >> 1]
                out.append((b >> 4) if (n & 1) else (b & 15))
    return out

def swizzle(idx, w, h, bpp):
    """inverse of unswizzle: linear index list -> stored bytes."""
    w32, h32 = ct32_dims(w, h, bpp)
    mem = bytearray(max(8192 * 64, w * h))
    if bpp == 8:
        for y in range(h):
            for x in range(w): mem[a8(x, y, w)] = idx[y*w + x]
    else:
        for y in range(h):
            for x in range(w):
                n = a4(x, y, w); v = idx[y*w + x] & 15
                if n & 1: mem[n >> 1] = (mem[n >> 1] & 0x0F) | (v << 4)
                else: mem[n >> 1] = (mem[n >> 1] & 0xF0) | v
    out = bytearray(w32 * h32 * 4)
    for y in range(h32):
        for x in range(w32):
            a = a32(x, y, w32); i = (y * w32 + x) * 4
            out[i:i+4] = mem[a:a+4]
    return bytes(out)

def clut_csm1(i):
    # CSM1 8-bit CLUT order: within each 32 entries, 8..15 <-> 16..23
    return (i & ~0x18) | ((i & 0x08) << 1) | ((i & 0x10) >> 1)
