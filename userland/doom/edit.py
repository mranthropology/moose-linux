#!/usr/bin/env python3
"""edit.py DIR: the changes to GBADoom's source, each tied to the text it replaces."""
import re, sys
R = sys.argv[1]
def ed(f, *subs):
    p = f"{R}/{f}"; s = open(p, encoding="latin-1").read()
    for a, b in subs:
        if s.count(a) != 1: sys.exit(f"{f}: {s.count(a)} matches for {a[:70]!r}")
        s = s.replace(a, b)
    open(p, "w", encoding="latin-1").write(s)

# reciprocals: computed, not a 1 MB table
ed("include/m_recip.h", ("extern const int reciprocalTable[];\nextern const unsigned char shiftTable[];",
 "/* Moose: the GBA keeps a 1 MB table of these in ROM. */\nstatic inline __attribute__((always_inline)) int Recip(unsigned int v)\n"
 "{\n    return v < 3 ? (v ? 0x7fffffff : 0) : (int)(0xffffffffu / v);\n}"))
ed("include/m_fixed.h", ("    const unsigned int shift = shiftTable[val >> FRACBITS];\n\n    const fixed_t result = (reciprocalTable[val >> shift] >> shift);",
 "    const fixed_t result = Recip(val);"),
 ("#ifndef GBA\n    return ((unsigned)", "#ifndef __arm__\n    return ((unsigned)"))
ed("source/fixeddiv.s", (".section .iwram\n", ".text\n"))

# the WAD is a file: pinned lumps, and a cache for the big ones (moose.c)
ed("include/w_wad.h",
 ("int PUREFUNC W_CheckNumForName(const char* name);", "int W_CheckNumForName(const char* name);"),
 ("int PUREFUNC W_GetNumForName (const char* name);", "int W_GetNumForName (const char* name);"),
 ("const void* PUREFUNC W_CacheLumpNum (int lump);",
  "//\n// Moose: W_CacheLumpNum reads a lump into the zone and keeps it (until the\n"
  "// level ends, if loaded by P_SetupLevel). W_TempLumpNum's pointer is only\n"
  "// good until the next W_Temp* call: sprites, flats, pictures.\n//\n"
  "const void* W_CacheLumpNum (int lump);\nconst void* W_TempLumpNum (int lump);\n"
  "void W_ReadLump (int lump, int ofs, void* dest, int len);\n"
  "extern int w_pintag;                  // PU_STATIC, or PU_LEVEL in P_SetupLevel\n\n"
  "// A 128 byte texture column of the COLPOOL lump, as W_TempLumpNum.\n"
  "#define COLBLOCK_SHIFT 5              // columns read at a time: 32, 4 KB\n"
  "extern const byte** w_colblock;\nconst byte* W_LoadColBlock (int block);\n"
  "static inline const byte* W_TexColumn (unsigned int id)\n{\n"
  "    const byte* p = w_colblock[id >> COLBLOCK_SHIFT];\n\n"
  "    if (!p)\n        p = W_LoadColBlock(id >> COLBLOCK_SHIFT);\n"
  "    return p + ((id & ((1 << COLBLOCK_SHIFT) - 1)) << 7);\n}\n\n"
  "// width, left and top offset of a sprite, kept for every sprite seen\n"
  "const short* W_SpriteInfo (int lump);"))

ed("source/d_main.c",
 ("    CheckIWAD2(doom_iwad, &_g->gamemode, &_g->haswolflevels);\n\n#ifndef GBA", "    CheckIWAD2(W_Header(), &_g->gamemode, &_g->haswolflevels);\n\n#ifndef GBA"),
 ("const filelump_t* fileinfo = (const filelump_t*)&iwad_data[header->infotableofs];", "const filelump_t* fileinfo = W_Directory();"),
 ("    wipe = (_g->gamestate != _g->wipegamestate);", "    wipe = false;   // Moose: no screen wipe (it needs a second buffer)"),
 ("    if (timedemo)\n", "    if (moose_warp)\n    {\n        _g->singletics = moose_bench > 0;\n        G_DeferedInitNew(startskill, 1, moose_warp);\n    }\n    else if (timedemo)\n"),
 ("static void D_UpdateFPS(void);\n", "static void D_UpdateFPS(void);\n\nextern int moose_warp, moose_bench;\nconst void* W_Header(void);\nconst filelump_t* W_Directory(void);\nvoid Moose_Frame(void);\n"),
 ("        D_Display();\n\n", "        D_Display();\n        Moose_Frame();\n\n"))

ed("source/z_zone.c",
 ("const unsigned int maxHeapSize = (256 * 1024);\n\n#ifndef GBA\nstatic int running_count = 0;\n#endif", "unsigned int maxHeapSize = (256 * 1024);\nint z_used, z_peak, z_trace;"),
 ("#ifndef GBA\n    running_count -= block->size;\n    lprintf(\"Free: %d\", running_count);\n#endif", "    z_used -= block->size;"),
 ("#ifndef GBA\n    running_count += base->size;\n    lprintf(\"Alloc: %d (%d)\", base->size, running_count);\n#endif", "    z_used += base->size;\n    if (z_used > z_peak)\n        z_peak = z_used;\n    if (z_trace && size >= 500)\n        lprintf(\"zone: %d tag %d (%d)\\n\", size, tag, z_used);"))

ed("source/p_setup.c",
 ("    P_LoadSectors   (lumpnum+ML_SECTORS);", "    w_pintag = PU_LEVEL;\n\n    P_LoadSectors   (lumpnum+ML_SECTORS);"),
 ("    P_LoadReject(lumpnum);\n\n", "    P_LoadReject(lumpnum);\n\n    w_pintag = PU_STATIC;\n\n"))

# textures: each texture's column numbers, not the whole 41 KB lump
ed("source/r_data.c",
 ("    texture_t* texture = Z_Malloc(sizeof(const texture_t), PU_LEVEL, (void**)&textures[texture_num]);",
  "    //Composited columns, built by GbaWadUtil: this texture's numbers.\n"
  "    const int texcols = W_GetNumForName(\"TEXCOLS\");\n    unsigned int ofs[2];\n"
  "    W_ReadLump(texcols, 4 + texture_num * 4, ofs, sizeof(ofs));\n"
  "    if (texture_num == _g->numtextures - 1)\n        ofs[1] = W_LumpLength(texcols);\n\n"
  "    texture_t* texture = Z_Malloc(sizeof(texture_t) + ofs[1] - ofs[0], PU_LEVEL, (void**)&textures[texture_num]);\n"
  "    W_ReadLump(texcols, ofs[0], texture + 1, ofs[1] - ofs[0]);"),
 ("    //Composited columns, built by GbaWadUtil.\n    const byte* texcols = W_CacheLumpName(\"TEXCOLS\");\n    texture->colids = (const unsigned short*)(texcols + ((const unsigned int*)texcols)[1 + texture_num]);",
  "    texture->colids = (const unsigned short*)(texture + 1);"),
 ("    if (W_CheckNumForName(\"TEXCOLS\") == -1 || *(const int*)W_CacheLumpName(\"TEXCOLS\") != _g->numtextures)",
  "    int numtexcols;\n    W_ReadLump(W_GetNumForName(\"TEXCOLS\"), 0, &numtexcols, 4);\n    if (numtexcols != _g->numtextures)"),
 ("    texcolpool = W_CacheLumpName(\"COLPOOL\");\n", ""))
ed("include/r_main.h", ("extern const byte* texcolpool;                  // 128 byte texture columns from COLPOOL\n", ""))

ed("source/r_patch.c",
 ("    const patch_t* patch = W_CacheLumpNum(lump);\n\n    return patch->width;", "    const patch_t* patch = W_TempLumpNum(lump);\n\n    return patch->width;"),
 ("    const patch_t* patch = W_CacheLumpNum(lump);\n\n    return patch->height;", "    const patch_t* patch = W_TempLumpNum(lump);\n\n    return patch->height;"))

ed("source/v_video.c",
 ("src = W_CacheLumpNum(lump =", "src = W_TempLumpNum(lump ="),
 ("    V_DrawPatch(x, y, scrn, W_CacheLumpNum(lump));", "    V_DrawPatch(x, y, scrn, W_TempLumpNum(lump));"),
 ("    V_DrawRawStrip(W_CacheLumpNum(lump), RAWPAGE_WIDTH, 0);", "    W_ReadLump(lump, 0, _g->screens[0].data, RAWPAGE_WIDTH * RAWPAGE_HEIGHT);"),
 ("    const unsigned short* gbapal = (const unsigned short*)W_CacheLumpName(\"GBAPAL\");\n\n    _g->pallete_lump = gbapal + index * GBAPAL_PALETTES * GBAPAL_COLOURS;",
  "    //One gamma level's palettes (7 KB of the 35).\n    static unsigned short pal[GBAPAL_PALETTES * GBAPAL_COLOURS];\n\n"
  "    W_ReadLump(W_GetNumForName(\"GBAPAL\"), index * sizeof(pal), pal, sizeof(pal));\n    _g->pallete_lump = pal;"))

ed("include/vram_spare.h",
 ("    short unused[(VRAM_TAIL_SIZE - NUMCOLORMAPS * 256 - MAXDRAWSEGS * 12 - FLAT_CACHE_SLOTS * FLAT_SIZE) / 2];\n\n    //Flats are read from here as VRAM is faster than ROM.\n    //Filled with BlockCopy.\n    byte flatCache[FLAT_CACHE_SLOTS][FLAT_SIZE];\n", ""),
 ("static_assert(sizeof(vram_tail_t) == VRAM_TAIL_SIZE, \"vram_tail must exactly fill the page 2 gap and OBJ VRAM\");\n", ""))

ed("include/r_defs.h", ("  const patch_t* patch;\n\n  unsigned int mobjflags;", "  int lump;                     // the patch (Moose: fetched when drawn)\n\n  unsigned int mobjflags;"))

p = f"{R}/source/r_hotpath.iwram.c"; s = open(p, encoding="latin-1").read()
a = s.index("static const byte* R_GetFlat(int lump)"); b = s.index("static void R_AddFlatStat(")
s = s[:a] + "static const byte* R_GetFlat(int lump)\n{\n    return W_TempLumpNum(lump);\n}\n\n" + s[b:]
a = s.index("static void R_AddFlatStat("); b = s.index("// New function, by Lee Killough\n\nstatic void R_DoDrawPlane")
s = s[:a] + s[b:]
s = s.replace("static int flatCacheLump[FLAT_CACHE_SLOTS] = {-1, -1};", "")
open(p, "w", encoding="latin-1").write(s)
ed("source/r_hotpath.iwram.c",
 ("    const unsigned int shift = shiftTable[val >> FRACBITS];\n\n    const fixed_t result = (reciprocalTable[val >> shift] >> shift);", "    const fixed_t result = Recip(val);"),
 ("            R_AddFlatStat(lump, area);\n", "            (void)area;\n"),
 ("    R_UpdateFlatCache();\n", ""),
 ("(spr->patch->topoffset << FRACBITS)", "(W_SpriteInfo(spr->lump)[2] << FRACBITS)"),
 ("static flat_stat_t flatStats[MAX_FLAT_STATS];\nstatic unsigned int numFlatStats;\n", ""),
 ("    const patch_t* patch = vis->patch;\n", "    const patch_t* patch = W_TempLumpNum(vis->lump);\n"),
 ("    const patch_t *patch = vis->patch;\n", "    const patch_t *patch = W_TempLumpNum(vis->lump);\n"),
 ("    return texcolpool + (texture->colids[texcolumn & texture->widthmask] << 7);", "    return W_TexColumn(texture->colids[texcolumn & texture->widthmask]);"),
 ("    dcvars->source = texcolpool + (texture->colids[xc] << 7);", "    dcvars->source = W_TexColumn(texture->colids[xc]);"),
 ("const byte* texcolpool;\n", ""),
 ("    const patch_t* patch = W_CacheLumpNum(sprframe->lump[0]+_g->firstspritelump);", "    const int lump = sprframe->lump[0]+_g->firstspritelump;\n    const struct { short width, leftoffset, topoffset; } *patch = (const void*)W_SpriteInfo(lump);"),
 ("    const patch_t* patch = W_CacheLumpNum(sprframe->lump[rot] + _g->firstspritelump);", "    const int lump = sprframe->lump[rot] + _g->firstspritelump;\n    const struct { short width, leftoffset, topoffset; } *patch = (const void*)W_SpriteInfo(lump);"),
 ("    vis->patch = patch;", "    vis->lump = lump;"),
 ("    vis.patch = patch;", "    vis.lump = lump;"))
s = open(p, encoding="latin-1").read()
a = s.index("int I_GetTime(void)\n"); d = 0; i = s.index("{", a)
while True:
    d += {"{": 1, "}": -1}.get(s[i], 0); i += 1
    if not d: break
s = s[:a] + "//I_GetTime is in moose.c\n" + s[i:]
open(p, "w", encoding="latin-1").write(s)

ed("include/doomdef.h", ("#include <limits.h>\n\n// this should", "#include <limits.h>\n#include <stddef.h>\n\nchar* strupr(char* s);               // moose.c\nchar* itoa(int v, char* s, int base);\n\n// this should"))
ed("source/r_hotpath.iwram.c", ("#include \"w_wad.h\"\n", "#include <stddef.h>\n#include \"w_wad.h\"\n"))
ed("source/r_data.c", ("#include \"w_wad.h\"\n", "#include \"doomdef.h\"\n#include \"w_wad.h\"\n"))

# the zone in pieces: free memory is rarely in one
p = f"{R}/source/z_zone.c"; s = open(p, encoding="latin-1").read()
a = s.index("    unsigned int heapSize = maxHeapSize;"); b = s.index("    // set the entire zone to one free block")
s = s[:a] + "    unsigned int heapSize;\n\n    mainzone = Z_Area(&heapSize);\n\n" + s[b:]
s = s.replace("    block->size = heapSize - sizeof(memzone_t);\n}", """    block->size = heapSize - sizeof(memzone_t);

    // The other areas: a block in use that nothing frees keeps each from
    // being merged with the one before.
    for (;;)
    {
        memblock_t* last = mainzone->blocklist.prev;
        memblock_t* wall = Z_Area(&heapSize);

        if (!wall)
            break;

        block = wall + 1;
        wall->size = sizeof(*wall);
        wall->tag = PU_STATIC;
        wall->user = (void *)2;
        wall->prev = last;
        wall->next = block;
        last->next = wall;
        block->size = heapSize - sizeof(*wall);
        block->tag = 0;
        block->user = NULL;
        block->prev = wall;
        block->next = &mainzone->blocklist;
        mainzone->blocklist.prev = block;
    }
}""", 1)
s = s.replace("unsigned int maxHeapSize = (256 * 1024);\n", "void* Z_Area(unsigned int* size);       // moose.c: the next piece of memory, or NULL\n")
open(p, "w", encoding="latin-1").write(s)

ed("source/z_zone.c", ("        if ( (byte *)block + block->size != (byte *)block->next)", "        // (a wall, the start of another area, is only a header)\n        if ( (byte *)block + block->size != (byte *)block->next && block->next->size != sizeof(memblock_t))"))

# the title stays: the recorded demos play levels that need more memory
ed("source/d_main.c", ("    if (--_g->pagetic < 0)\n        D_AdvanceDemo();", "    (void)0;"))
ed("source/v_video.c", ("    W_ReadLump(lump, 0, _g->screens[0].data, RAWPAGE_WIDTH * RAWPAGE_HEIGHT);", "    memcpy(_g->screens[0].data, W_TempLumpNum(lump), RAWPAGE_WIDTH * RAWPAGE_HEIGHT);"))

# Memory for the bigger levels.
# The status bar's faces: one shows at a time, so they come from the cache
p = f"{R}/source/st_stuff.c"; s = open(p, encoding="latin-1").read()
n = s.count("_g->faces[facenum++] = W_CacheLumpName(")
assert n == 8, n
s = s.replace("_g->faces[facenum++] = W_CacheLumpName(", "_g->faces[facenum++] = (const patch_t*)(size_t)W_GetNumForName(")
open(p, "w", encoding="latin-1").write(s)
ed("source/st_lib.c", ("            V_DrawPatchNoScale(mi->x, mi->y, mi->p[inum]);",
 "        {\n            const patch_t* patch = mi->p[inum];\n\n            if ((size_t)patch < 4096)   // a lump number (faces)\n"
 "                patch = W_TempLumpNum((int)(size_t)patch);\n\n            V_DrawPatchNoScale(mi->x, mi->y, patch);\n        }"))
s = open(f"{R}/source/st_lib.c", encoding="latin-1").read()
if '"w_wad.h"' not in s:
    i = s.index("#include"); open(f"{R}/source/st_lib.c", "w", encoding="latin-1").write(s[:i] + '#include "w_wad.h"\n' + s[i:])
# the intermission's pictures
ed("source/wi_stuff.c", ("        const patch_t* patch = W_CacheLumpName(c[i]);", "        const patch_t* patch = W_TempLumpNum(W_GetNumForName(c[i]));"),
 ("        _g->num[i] = W_CacheLumpName(name);", "        w_pintag = PU_LEVEL;    // until the next level is loaded\n        _g->num[i] = W_CacheLumpName(name);\n        w_pintag = PU_STATIC;"))
# level data: the things first, while there is a big block (P_NewMobj gets
# memory for any that don't fit one by one), and free their lump too
ed("source/p_setup.c",
 ("    Z_FreeTags(PU_LEVEL, PU_PURGELEVEL-1);", "    Z_FreeTags(PU_LEVEL, PU_PURGELEVEL-1);\n    W_FreeLevel();"),
 ("    w_pintag = PU_LEVEL;\n", "    w_pintag = PU_LEVEL;\n\n    P_AllocThings(lumpnum+ML_THINGS);\n"),
 ("    w_pintag = PU_STATIC;\n", ""),
 ("    P_LoadThings(lumpnum+ML_THINGS);\n", "    P_LoadThings(lumpnum+ML_THINGS);\n    w_pintag = PU_STATIC;\n"),
 ("""    _g->thingPool = Z_Calloc(numthings, sizeof(mobj_t), PU_LEVEL, NULL);
    _g->thingPoolSize = numthings;

    for(int i = 0; i < numthings; i++)
    {
        _g->thingPool[i].type = MT_NOTHING;
    }

""", ""),
 ("static void P_LoadThings (int lump)\n", """static void P_AllocThings (int lump)
{
    int numthings = W_LumpLength (lump) / sizeof(mapthing_t);
    int room = Z_Largest() / sizeof(mobj_t);

    if (numthings > room)
        numthings = room;

    _g->thingPool = Z_Calloc(numthings, sizeof(mobj_t), PU_LEVEL, NULL);
    _g->thingPoolSize = numthings;

    for(int i = 0; i < numthings; i++)
    {
        _g->thingPool[i].type = MT_NOTHING;
    }
}

static void P_LoadThings (int lump)
"""))
ed("include/w_wad.h", ("const void* W_TempLumpNum (int lump);\n", "const void* W_TempLumpNum (int lump);\nvoid W_FreeLevel(void);\nint Z_Largest(void);\n"))
# first fit, from the start: what stays goes in the small areas (Z_Area gives
# those first) and the big ones are whole when a level is loaded
ed("source/z_zone.c", ("    base = mainzone->rover;\n\n    if (!base->prev->user)", "    base = mainzone->blocklist.next;\n\n    if (!base->prev->user)"))
s = open(f"{R}/source/z_zone.c", encoding="latin-1").read()
s += """
int Z_Largest(void)
{
    const memblock_t* b;
    int n = 0;

    for (b = mainzone->blocklist.next; b != &mainzone->blocklist; b = b->next)
        if (!b->user && b->size > n)
            n = b->size;

    return n - sizeof(memblock_t);
}
"""
open(f"{R}/source/z_zone.c", "w", encoding="latin-1").write(s)

p = f"{R}/source/st_lib.c"; s = open(p, encoding="latin-1").read()
i = s.index("STlib_growArea"); j = s.index("\n{", i) + 2
name = re.search(r"const patch_t\s*\*\s*(\w+)", s[i:j]).group(1)
s = s[:j] + f"\n    if ((size_t){name} < 4096)    // a lump number (faces)\n        {name} = W_TempLumpNum((int)(size_t){name});\n" + s[j:]
open(p, "w", encoding="latin-1").write(s)
