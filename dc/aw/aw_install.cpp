// MAME Atomiswave zip -> decrypted chips + .aw descriptor, on the console. See aw_install.h.
// The cipher is the Atomiswave cartridge cipher, as in tools/aw/aw_kit.py (Flycast awcartridge.cpp, from MAME;
// BSD-3-Clause, Olivier Galibert and Andreas Naive).

#include "dc/aw/aw_install.h"
#include "dc/aw/aw_games.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <zlib.h>

// -- Games ---------------------------------------------------------------------

const AwGameInfo* aw_game_by_id(const char* id)
{
	for (int i = 0; i < AW_GAME_COUNT; i++)
		if (strcasecmp(k_aw_games[i].id, id) == 0)
			return &k_aw_games[i];
	return NULL;
}

const AwGameInfo* aw_zip_game(const char* zip_path)
{
	const char* base = strrchr(zip_path, '/');
	base = base ? base + 1 : zip_path;
	const char* dot = strrchr(base, '.');
	if (!dot || strcasecmp(dot, ".zip") != 0)
		return NULL;
	char id[32];
	const size_t n = (size_t)(dot - base);
	if (n == 0 || n >= sizeof(id))
		return NULL;
	memcpy(id, base, n);
	id[n] = 0;
	return aw_game_by_id(id);
}

const char* aw_info_title(const AwGameInfo* g) { return g ? g->title : ""; }
const char* aw_info_id(const AwGameInfo* g) { return g ? g->id : ""; }

void aw_install_descriptor_path(const AwGameInfo* g, const char* data_root, char* out, u32 out_size)
{
	snprintf(out, out_size, "%sdiscs/%s.aw", data_root, g->id);
}

// -- SHA-1 ---------------------------------------------------------------------

struct Sha1
{
	u32 h[5];
	u64 len;
	u8 buf[64];
	u32 fill;
};

static u32 rol(u32 x, int n) { return (x << n) | (x >> (32 - n)); }

static void sha1_block(Sha1* s, const u8* p)
{
	u32 w[80];
	for (int i = 0; i < 16; i++)
		w[i] = ((u32)p[i * 4] << 24) | ((u32)p[i * 4 + 1] << 16) | ((u32)p[i * 4 + 2] << 8) | p[i * 4 + 3];
	for (int i = 16; i < 80; i++)
		w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	u32 a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
	for (int i = 0; i < 80; i++)
	{
		u32 f, k;
		if (i < 20)      { f = (b & c) | (~b & d);           k = 0x5A827999u; }
		else if (i < 40) { f = b ^ c ^ d;                    k = 0x6ED9EBA1u; }
		else if (i < 60) { f = (b & c) | (b & d) | (c & d);  k = 0x8F1BBCDCu; }
		else             { f = b ^ c ^ d;                    k = 0xCA62C1D6u; }
		const u32 t = rol(a, 5) + f + e + k + w[i];
		e = d; d = c; c = rol(b, 30); b = a; a = t;
	}
	s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}

static void sha1_init(Sha1* s)
{
	s->h[0] = 0x67452301u; s->h[1] = 0xEFCDAB89u; s->h[2] = 0x98BADCFEu; s->h[3] = 0x10325476u; s->h[4] = 0xC3D2E1F0u;
	s->len = 0;
	s->fill = 0;
}

static void sha1_update(Sha1* s, const u8* p, u32 n)
{
	s->len += n;
	while (n)
	{
		if (s->fill == 0 && n >= 64)
		{
			sha1_block(s, p);
			p += 64;
			n -= 64;
			continue;
		}
		u32 take = 64 - s->fill;
		if (take > n)
			take = n;
		memcpy(s->buf + s->fill, p, take);
		s->fill += take;
		p += take;
		n -= take;
		if (s->fill == 64)
		{
			sha1_block(s, s->buf);
			s->fill = 0;
		}
	}
}

static void sha1_final(Sha1* s, u8 out[20])
{
	const u64 bits = s->len * 8u;
	u8 pad = 0x80;
	sha1_update(s, &pad, 1);
	pad = 0;
	while (s->fill != 56)
		sha1_update(s, &pad, 1);
	u8 lenb[8];
	for (int i = 0; i < 8; i++)
		lenb[i] = (u8)(bits >> (56 - 8 * i));
	sha1_update(s, lenb, 8);
	for (int i = 0; i < 5; i++)
	{
		out[i * 4] = (u8)(s->h[i] >> 24);
		out[i * 4 + 1] = (u8)(s->h[i] >> 16);
		out[i * 4 + 2] = (u8)(s->h[i] >> 8);
		out[i * 4 + 3] = (u8)s->h[i];
	}
}

// -- Cipher --------------------------------------------------------------------

static const u8 k_perm[4][16] = {
	{ 14, 1, 11, 15, 7, 3, 8, 13, 0, 4, 2, 12, 6, 10, 5, 9 },
	{ 8, 10, 1, 3, 7, 4, 11, 2, 5, 15, 6, 0, 12, 13, 9, 14 },
	{ 4, 5, 9, 6, 1, 13, 7, 11, 10, 0, 14, 12, 8, 15, 2, 3 },
	{ 12, 7, 11, 2, 0, 5, 15, 6, 1, 8, 14, 4, 9, 13, 3, 10 },
};

static const u8 k_s0[4][32] = {
	{ 11, 8, 6, 25, 2, 7, 23, 28, 5, 10, 21, 20, 1, 26, 17, 19, 14, 27, 22, 30, 15, 4, 9, 24, 31, 3, 16, 12, 0, 18, 29, 13 },
	{ 9, 15, 28, 7, 13, 24, 2, 23, 21, 1, 22, 16, 18, 8, 17, 31, 27, 6, 30, 12, 4, 20, 5, 19, 0, 25, 3, 29, 10, 14, 11, 26 },
	{ 17, 25, 29, 27, 5, 11, 10, 21, 2, 8, 13, 0, 30, 3, 14, 16, 22, 1, 7, 15, 31, 18, 4, 20, 9, 19, 26, 24, 23, 28, 12, 6 },
	{ 7, 21, 9, 20, 10, 28, 31, 11, 16, 15, 14, 30, 27, 23, 5, 25, 0, 22, 24, 2, 6, 17, 3, 18, 4, 12, 13, 19, 26, 1, 29, 8 },
};
static const u8 k_s1[4][16] = {
	{ 13, 5, 9, 6, 4, 2, 11, 10, 12, 0, 8, 1, 3, 14, 15, 7 },
	{ 5, 2, 13, 11, 8, 6, 12, 1, 4, 3, 0, 10, 14, 15, 7, 9 },
	{ 15, 3, 2, 11, 7, 14, 6, 12, 1, 13, 0, 8, 9, 4, 10, 5 },
	{ 10, 6, 5, 1, 13, 0, 9, 2, 15, 14, 7, 11, 8, 3, 12, 4 },
};
static const u8 k_s2[4][16] = {
	{ 1, 13, 11, 3, 8, 7, 9, 10, 12, 15, 4, 14, 0, 5, 6, 2 },
	{ 11, 6, 10, 0, 12, 1, 8, 14, 2, 9, 13, 3, 7, 4, 15, 5 },
	{ 6, 12, 5, 7, 4, 8, 2, 3, 1, 14, 13, 11, 9, 10, 0, 15 },
	{ 8, 6, 15, 13, 2, 7, 1, 3, 11, 0, 14, 10, 4, 5, 12, 9 },
};
static const u8 k_s3[4][8] = {
	{ 3, 0, 5, 6, 2, 4, 1, 7 },
	{ 1, 5, 6, 2, 4, 7, 3, 0 },
	{ 5, 1, 0, 3, 4, 6, 2, 7 },
	{ 6, 5, 4, 1, 0, 2, 3, 7 },
};
static const u16 k_xor[16] = { 0x0000, 0x0000, 0x97CF, 0x4BE3, 0x2255, 0x8DD6, 0x0000, 0xC6A2,
                               0xA1E8, 0xB3BF, 0x3B1A, 0x547A, 0x0000, 0x935F, 0x0000, 0x0000 };
static const u8 k_addr_swap[16] = { 13, 5, 2, 14, 10, 9, 4, 15, 11, 6, 1, 12, 8, 7, 3, 0 };

static u16 bitswap16(u32 val, const u8* vec)
{
	u32 out = 0;
	for (int i = 0; i < 16; i++)
		out |= ((val >> vec[i]) & 1u) << (15 - i);
	return (u16)out;
}

// 3 x 64K entries: the cipher repeats every 65536 words.
static u16* s_text;
static u16* s_addr;
static u16* s_fin;

static bool cipher_init(u8 key)
{
	if (!s_text)
	{
		s_text = (u16*)malloc(3u * 65536u * sizeof(u16));
		if (!s_text)
			return false;
		s_addr = s_text + 65536;
		s_fin = s_addr + 65536;
	}
	const u8* pbox = k_perm[(key >> 6) & 3];
	const int sb = (key >> 4) & 3;
	const u16 x = k_xor[key & 15];
	u8 text_vec[16];
	for (int i = 0; i < 16; i++)
		text_vec[i] = pbox[15 - i];
	for (u32 v = 0; v < 65536u; v++)
	{
		s_text[v] = bitswap16(v, text_vec);
		s_addr[v] = bitswap16(v, k_addr_swap);
		s_fin[v] = (u16)(((k_s3[sb][v >> 13] << 13) | (k_s2[sb][(v >> 9) & 15] << 9) |
		                  (k_s1[sb][(v >> 5) & 15] << 5) | k_s0[sb][v & 31]) ^ x);
	}
	return true;
}

static void cipher_run(u8* p, u32 bytes, u32 word_addr)
{
	for (u32 i = 0; i + 1 < bytes; i += 2, word_addr++)
	{
		const u16 w = (u16)(p[i] | (p[i + 1] << 8));
		const u16 d = s_fin[s_text[w] ^ s_addr[word_addr & 0xFFFFu]];
		p[i] = (u8)d;
		p[i + 1] = (u8)(d >> 8);
	}
}

// -- Install state -------------------------------------------------------------

#define IN_BUF  (256u * 1024u)
#define OUT_BUF (256u * 1024u)

struct ZipEntry
{
	u32 method, crc, csize, usize, data_off;
};

static const AwGameInfo* s_game;
static FILE* s_zip;
static FILE* s_out;
static ZipEntry s_ent[AW_MAX_CHIPS];
static char s_root[256];
static char s_desc[512];
static char s_status[128];
static char s_error[640];
static int s_chip;          // chip being written, -1 before the first
static bool s_open;         // s_zs initialised for s_chip
static z_stream s_zs;
static u8* s_in;
static u8* s_outb;
static u32 s_csize_left, s_done, s_crc;
static u64 s_total, s_written;
static Sha1 s_sha;

static u32 rd16(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8); }
static u32 rd32(const u8* p) { return rd16(p) | (rd16(p + 2) << 16); }

static void close_all()
{
	if (s_open)
	{
		inflateEnd(&s_zs);
		s_open = false;
	}
	if (s_out)
	{
		fclose(s_out);
		s_out = NULL;
	}
	if (s_zip)
	{
		fclose(s_zip);
		s_zip = NULL;
	}
	free(s_in);
	free(s_outb);
	s_in = s_outb = NULL;
	free(s_text);
	s_text = s_addr = s_fin = NULL;
}

static bool fail(const char* fmt, const char* a = "", const char* b = "")
{
	snprintf(s_error, sizeof(s_error), fmt, a, b);
	printf("[awinst] error: %s\n", s_error);
	close_all();
	return false;
}

static const char* base_name(const char* p)
{
	const char* s = strrchr(p, '/');
	return s ? s + 1 : p;
}

// Fills s_ent from the zip's central directory: each chip must be there, with the size and CRC32 of the MAME dump.
static bool read_directory(const char* zip_path)
{
	if (fseek(s_zip, 0, SEEK_END) != 0)
		return fail("cannot read %s", zip_path);
	const long fsize = ftell(s_zip);
	if (fsize < 22)
		return fail("%s is not a zip", zip_path);
	u32 tail = fsize < 65557 ? (u32)fsize : 65557u;
	u8* t = (u8*)malloc(tail);
	if (!t)
		return fail("out of memory");
	fseek(s_zip, fsize - (long)tail, SEEK_SET);
	if (fread(t, 1, tail, s_zip) != tail)
	{
		free(t);
		return fail("cannot read %s", zip_path);
	}
	int eocd = -1;
	for (int i = (int)tail - 22; i >= 0; i--)
		if (rd32(t + i) == 0x06054B50u)
		{
			eocd = i;
			break;
		}
	if (eocd < 0)
	{
		free(t);
		return fail("%s is not a zip", zip_path);
	}
	const u32 cd_size = rd32(t + eocd + 12), cd_off = rd32(t + eocd + 16);
	free(t);
	if (cd_size == 0xFFFFFFFFu || cd_off == 0xFFFFFFFFu || (long)cd_off + (long)cd_size > fsize)
		return fail("%s: unsupported zip (zip64?)", zip_path);
	u8* cd = (u8*)malloc(cd_size);
	if (!cd)
		return fail("out of memory");
	fseek(s_zip, (long)cd_off, SEEK_SET);
	if (fread(cd, 1, cd_size, s_zip) != cd_size)
	{
		free(cd);
		return fail("cannot read %s", zip_path);
	}

	bool found[AW_MAX_CHIPS] = {};
	u32 local[AW_MAX_CHIPS] = {};
	for (u32 p = 0; p + 46 <= cd_size && rd32(cd + p) == 0x02014B50u;)
	{
		const u32 nlen = rd16(cd + p + 28), xlen = rd16(cd + p + 30), clen = rd16(cd + p + 32);
		if (p + 46 + nlen > cd_size)
			break;
		char name[128];
		const u32 n = nlen < sizeof(name) - 1 ? nlen : (u32)sizeof(name) - 1;
		memcpy(name, cd + p + 46, n);
		name[n] = 0;
		const char* bn = base_name(name);
		for (int c = 0; c < s_game->chip_count; c++)
			if (!found[c] && strcmp(bn, s_game->chips[c].name) == 0)
			{
				found[c] = true;
				s_ent[c].method = rd16(cd + p + 10);
				s_ent[c].crc = rd32(cd + p + 16);
				s_ent[c].csize = rd32(cd + p + 20);
				s_ent[c].usize = rd32(cd + p + 24);
				local[c] = rd32(cd + p + 42);
			}
		p += 46 + nlen + xlen + clen;
	}
	free(cd);

	for (int c = 0; c < s_game->chip_count; c++)
	{
		const AwChipInfo* ci = &s_game->chips[c];
		if (!found[c])
			return fail("%s is missing from the zip", ci->name);
		if (s_ent[c].usize != ci->size || s_ent[c].crc != ci->crc32)
			return fail("%s is not the MAME dump (size or CRC32). Use the original set.", ci->name);
		if (s_ent[c].method != 0 && s_ent[c].method != 8)
			return fail("%s: unsupported compression in the zip", ci->name);
		u8 lh[30];
		fseek(s_zip, (long)local[c], SEEK_SET);
		if (fread(lh, 1, 30, s_zip) != 30 || rd32(lh) != 0x04034B50u)
			return fail("%s: damaged zip", ci->name);
		s_ent[c].data_off = local[c] + 30 + rd16(lh + 26) + rd16(lh + 28);
		s_total += ci->size;
	}
	return true;
}

bool aw_install_begin(const char* zip_path, const char* data_root)
{
	aw_install_cancel();
	s_error[0] = s_status[0] = s_desc[0] = 0;
	s_total = s_written = 0;
	s_chip = -1;
	s_game = aw_zip_game(zip_path);
	if (!s_game)
		return fail("%s is not a known Atomiswave set", base_name(zip_path));
	snprintf(s_root, sizeof(s_root), "%s", data_root);
	s_zip = fopen(zip_path, "rb");
	if (!s_zip)
		return fail("cannot open %s", zip_path);
	if (!read_directory(zip_path))
		return false;
	s_in = (u8*)malloc(IN_BUF);
	s_outb = (u8*)malloc(OUT_BUF);
	if (!s_in || !s_outb || !cipher_init(s_game->key))
		return fail("out of memory");

	char path[512];
	snprintf(path, sizeof(path), "%saw", s_root);
	mkdir(path, 0777);
	snprintf(path, sizeof(path), "%saw/%s", s_root, s_game->id);
	mkdir(path, 0777);
	snprintf(path, sizeof(path), "%saw/%s/roms", s_root, s_game->id);
	mkdir(path, 0777);
	snprintf(path, sizeof(path), "%sdiscs", s_root);
	mkdir(path, 0777);
	printf("[awinst] %s -> %saw/%s/roms (%u chips, %u MB)\n", zip_path, s_root, s_game->id,
	       (unsigned)s_game->chip_count, (unsigned)(s_total >> 20));
	return true;
}

static bool open_chip(int c)
{
	const AwChipInfo* ci = &s_game->chips[c];
	char path[512];
	snprintf(path, sizeof(path), "%saw/%s/roms/%s.dec", s_root, s_game->id, ci->name);
	s_out = fopen(path, "wb");
	if (!s_out)
		return fail("cannot write %s", path);
	if (fseek(s_zip, (long)s_ent[c].data_off, SEEK_SET) != 0)
		return fail("%s: damaged zip", ci->name);
	memset(&s_zs, 0, sizeof(s_zs));
	if (s_ent[c].method == 8)
	{
		if (inflateInit2(&s_zs, -MAX_WBITS) != Z_OK)
			return fail("zlib init failed");
		s_open = true;
	}
	s_csize_left = s_ent[c].csize;
	s_done = 0;
	s_crc = crc32(0L, Z_NULL, 0);
	sha1_init(&s_sha);
	snprintf(s_status, sizeof(s_status), "%s (%d/%d)", ci->name, c + 1, s_game->chip_count);
	return true;
}

// Next block of plain (still encrypted) chip bytes into s_outb. An even count except at the very end.
static int fill_block(u32 want)
{
	const AwChipInfo* ci = &s_game->chips[s_chip];
	if (s_ent[s_chip].method == 0)
	{
		u32 n = s_csize_left < want ? s_csize_left : want;
		if (n && fread(s_outb, 1, n, s_zip) != n)
			return -1;
		s_csize_left -= n;
		return (int)n;
	}
	s_zs.next_out = s_outb;
	s_zs.avail_out = want;
	while (s_zs.avail_out)
	{
		if (s_zs.avail_in == 0 && s_csize_left)
		{
			const u32 n = s_csize_left < IN_BUF ? s_csize_left : IN_BUF;
			if (fread(s_in, 1, n, s_zip) != n)
				return -1;
			s_csize_left -= n;
			s_zs.next_in = s_in;
			s_zs.avail_in = n;
		}
		const int r = inflate(&s_zs, Z_NO_FLUSH);
		if (r == Z_STREAM_END)
			break;
		if (r != Z_OK && !(r == Z_BUF_ERROR && s_zs.avail_in == 0 && s_csize_left == 0))
			return -1;
		if (r == Z_BUF_ERROR)
			break;
	}
	(void)ci;
	return (int)(want - s_zs.avail_out);
}

static bool finish_chip()
{
	const AwChipInfo* ci = &s_game->chips[s_chip];
	if (s_open)
	{
		inflateEnd(&s_zs);
		s_open = false;
	}
	const bool wrote = fflush(s_out) == 0;
	fclose(s_out);
	s_out = NULL;
	if (!wrote)
		return fail("cannot write %s (disk full?)", ci->name);
	if (s_crc != ci->crc32)
		return fail("%s: CRC32 mismatch after unpacking (damaged zip)", ci->name);
	if (s_chip == 0)
	{
		// A modified program chip can keep the CRC32 of the original. Only the SHA-1 tells them apart.
		u8 h[20];
		sha1_final(&s_sha, h);
		if (memcmp(h, ci->sha1, 20) != 0)
			return fail("%s is modified (SHA-1 differs from MAME). Convert it on a PC with tools/aw/aw_kit.py.",
			            ci->name);
	}
	printf("[awinst] %s OK\n", ci->name);
	return true;
}

static bool write_descriptor()
{
	char roms[384];
	snprintf(roms, sizeof(roms), "%saw/%s/roms", s_root, s_game->id);
	aw_install_descriptor_path(s_game, s_root, s_desc, sizeof(s_desc));
	FILE* f = fopen(s_desc, "w");
	if (!f)
		return fail("cannot write %s", s_desc);
	fprintf(f, "# %s, installed by NotDC AW from the MAME set %s.zip\n", s_game->title, s_game->id);
	fprintf(f, "mode=packed\ngame=%s\ntitle=%s\n", s_game->id, s_game->title);
	fprintf(f, "fmem1=%s/%s.dec\n", roms, s_game->chips[0].name);
	for (int c = 1; c < s_game->chip_count; c++)
		fprintf(f, "rom=%s/%s.dec 0x%08X\n", roms, s_game->chips[c].name, (unsigned)s_game->chips[c].offset);
	fprintf(f, "flash=%saw/%s/aw_flash.bin\n", s_root, s_game->id);
	const bool ok = fflush(f) == 0;
	fclose(f);
	if (!ok)
	{
		remove(s_desc);
		return fail("cannot write %s", s_desc);
	}
	printf("[awinst] wrote %s\n", s_desc);
	return true;
}

int aw_install_step(u32 budget)
{
	if (!s_game || s_error[0])
		return -1;
	while (budget)
	{
		if (!s_out)
		{
			if (s_chip + 1 >= s_game->chip_count)
			{
				if (!write_descriptor())
					return -1;
				close_all();
				s_game = NULL;
				snprintf(s_status, sizeof(s_status), "done");
				return 0;
			}
			if (!open_chip(++s_chip))
				return -1;
		}
		const AwChipInfo* ci = &s_game->chips[s_chip];
		u32 want = ci->size - s_done;
		if (want > OUT_BUF)
			want = OUT_BUF;
		const int got = want ? fill_block(want) : 0;
		if (got < 0 || (got == 0 && want))
		{
			fail("%s: damaged zip (inflate)", ci->name);
			return -1;
		}
		s_crc = crc32(s_crc, s_outb, (uInt)got);
		if (s_chip == 0)
			sha1_update(&s_sha, s_outb, (u32)got);
		cipher_run(s_outb, (u32)got, (ci->offset + s_done) / 2u);
		if (fwrite(s_outb, 1, (size_t)got, s_out) != (size_t)got)
		{
			fail("cannot write %s (disk full?)", ci->name);
			return -1;
		}
		s_done += (u32)got;
		s_written += (u32)got;
		budget = (u32)got >= budget ? 0 : budget - (u32)got;
		if (s_done == ci->size && !finish_chip())
			return -1;
	}
	return 1;
}

void aw_install_cancel()
{
	close_all();
	s_game = NULL;
}

u32 aw_install_permille()
{
	return s_total ? (u32)(s_written * 1000u / s_total) : 0;
}

const char* aw_install_status() { return s_status; }
const char* aw_install_error() { return s_error; }
const char* aw_install_descriptor() { return s_desc; }
