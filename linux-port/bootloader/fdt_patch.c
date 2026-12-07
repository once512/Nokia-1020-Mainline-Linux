/*
 * fdt_patch.c - Minimal, zero-allocation in-place FDT (Device Tree Blob) patcher
 */
#include <stdint.h>
#include <stddef.h>

#define FDT_MAGIC       0xD00DFEEDU
#define FDT_BEGIN_NODE  1U
#define FDT_END_NODE    2U
#define FDT_PROP        3U
#define FDT_NOP         4U
#define FDT_END         9U

static inline uint32_t be32_read(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline void be32_write(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)(v & 0xFFU);
}

static int str_eq(const char *a, const char *b)
{
	while (*a && *b) {
		if (*a != *b)
			return 0;
		a++;
		b++;
	}
	return (*a == '\0' && *b == '\0');
}

/* Match node name either exact or unit-name prefix (before '@') */
static int path_match(const char *cur_path, const char *want_path)
{
	return str_eq(cur_path, want_path);
}

int fdt_find_prop(uint8_t *fdt, uint32_t buf_size, const char *want_path,
		  const char *want_prop, uint8_t **val_out, uint32_t *len_out)
{
	if (!fdt || buf_size < 40)
		return -1;
	if (be32_read(fdt + 0) != FDT_MAGIC)
		return -2;

	uint32_t totalsize = be32_read(fdt + 4);
	uint32_t off_struct = be32_read(fdt + 8);
	uint32_t off_strings = be32_read(fdt + 12);
	if (totalsize > buf_size || off_struct >= totalsize || off_strings >= totalsize)
		return -3;

	uint32_t pos = off_struct;
	int depth = 0;
	char cur_path[256];
	uint32_t path_lens[16];
	cur_path[0] = '\0';
	path_lens[0] = 0;

	while (pos + 4 <= totalsize) {
		uint32_t tok = be32_read(fdt + pos);
		pos += 4;

		if (tok == FDT_BEGIN_NODE) {
			const char *name = (const char *)(fdt + pos);
			uint32_t nlen = 0;
			while (pos + nlen < totalsize && name[nlen] != '\0')
				nlen++;
			if (pos + nlen >= totalsize)
				return -4;
			pos = (pos + nlen + 1 + 3) & ~3U;

			if (depth < 15) {
				uint32_t plen = (depth == 0) ? 0 : path_lens[depth];
				if (depth == 0) {
					cur_path[0] = '/';
					cur_path[1] = '\0';
					path_lens[1] = 1;
				} else {
					uint32_t p = plen;
					if (p > 1 && p + 1 < sizeof(cur_path))
						cur_path[p++] = '/';
					for (uint32_t i = 0; i < nlen && p + 1 < sizeof(cur_path); i++)
						cur_path[p++] = name[i];
					cur_path[p] = '\0';
					path_lens[depth + 1] = p;
				}
			}
			depth++;
		} else if (tok == FDT_END_NODE) {
			if (depth > 0) {
				depth--;
				if (depth < 16)
					cur_path[path_lens[depth]] = '\0';
			}
		} else if (tok == FDT_PROP) {
			if (pos + 8 > totalsize)
				return -5;
			uint32_t plen = be32_read(fdt + pos);
			uint32_t nameoff = be32_read(fdt + pos + 4);
			pos += 8;
			if (pos + plen > totalsize || off_strings + nameoff >= totalsize)
				return -6;
			const char *pname = (const char *)(fdt + off_strings + nameoff);
			if (path_match(cur_path, want_path) && str_eq(pname, want_prop)) {
				*val_out = fdt + pos;
				*len_out = plen;
				return 0;
			}
			pos = (pos + plen + 3) & ~3U;
		} else if (tok == FDT_NOP) {
			continue;
		} else if (tok == FDT_END) {
			break;
		} else {
			return -7;
		}
	}
	return -8; /* not found */
}

int fdt_patch_u32(uint8_t *fdt, uint32_t buf_size, const char *node_path,
		  const char *prop_name, uint32_t val)
{
	uint8_t *p = NULL;
	uint32_t len = 0;
	int rc = fdt_find_prop(fdt, buf_size, node_path, prop_name, &p, &len);
	if (rc != 0)
		return rc;
	if (len < 4)
		return -9;
	be32_write(p, val);
	return 0;
}

int fdt_patch_u32_pair(uint8_t *fdt, uint32_t buf_size, const char *node_path,
		       const char *prop_name, uint32_t v0, uint32_t v1)
{
	uint8_t *p = NULL;
	uint32_t len = 0;
	int rc = fdt_find_prop(fdt, buf_size, node_path, prop_name, &p, &len);
	if (rc != 0)
		return rc;
	if (len < 8)
		return -9;
	be32_write(p + 0, v0);
	be32_write(p + 4, v1);
	return 0;
}

int fdt_patch_u32_array(uint8_t *fdt, uint32_t buf_size, const char *node_path,
			const char *prop_name, const uint32_t *vals, uint32_t count)
{
	uint8_t *p = NULL;
	uint32_t len = 0;
	int rc = fdt_find_prop(fdt, buf_size, node_path, prop_name, &p, &len);
	if (rc != 0)
		return rc;
	uint32_t max_u32 = len / 4;
	if (max_u32 == 0)
		return -9;
	for (uint32_t i = 0; i < max_u32; i++) {
		be32_write(p + i * 4, (i < count) ? vals[i] : 0U);
	}
	return 0;
}
