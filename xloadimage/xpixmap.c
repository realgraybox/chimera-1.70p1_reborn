/*
 * XPM images, read from memory. This replaces libXpm, of which only one function
 * was used. It reads the usual XPM 3 files: C source with one string for the size,
 * one for each colour and one for each line of pixels.
 */
#include <stdlib.h>
#include <string.h>
#include "common.h"
#include "copyright.h"
#include "xloadimage.h"

#define MAX_SIDE	16384
#define MAX_PIXELS	(64L * 1024 * 1024)
#define MAX_CPP		8		/* characters per pixel */

typedef struct {
    const char *chars;			/* in the file */
    unsigned int next;			/* next with the same hash, from 1; 0: none */
} Key;

typedef struct {
    const char *p, *end;
} Reader;

/* The next C string, skipping what is between them. */
static const char *nextString(Reader *r, size_t *len)
{
    const char *s;

    while (r->p < r->end && *r->p != '"') {
	if (r->end - r->p > 1 && r->p[0] == '/' && r->p[1] == '*') {
	    for (r->p += 2; r->p < r->end; r->p++)
		if (*r->p == '/' && r->p[-1] == '*')
		    break;
	}
	if (r->p < r->end)
	    r->p++;
    }
    if (r->p >= r->end)
	return NULL;
    s = ++r->p;
    while (r->p < r->end && *r->p != '"')
	r->p++;
    if (r->p >= r->end)
	return NULL;			/* cut off */
    *len = r->p++ - s;
    return s;
}

static int isBlank(int c)
{
    return c == ' ' || c == '\t';
}

/* The colour in "c #ff0000 m black s name": colour, grey or mono, best first. */
static int findColor(const char *s, size_t len, char *out, size_t size)
{
    static const char *const keys[] = { "c", "g", "g4", "m", "s" };
    const char *end = s + len;
    int best = 4, current = -1;
    size_t n = 0;

    *out = '\0';
    for (;;) {
	const char *w;
	size_t wl;
	int k;

	while (s < end && isBlank(*s))
	    s++;
	if (s == end)
	    break;
	for (w = s; s < end && !isBlank(*s); s++)
	    ;
	wl = s - w;
	for (k = 0; k < 5; k++)
	    if (strlen(keys[k]) == wl && !strncmp(keys[k], w, wl))
		break;
	/* a key must be followed by a value, and cannot be a value itself */
	if (k < 5 && (current < 0 || n > 0)) {
	    current = k;
	    if (k < best) {
		best = k;
		*out = '\0';
	    }
	    n = 0;
	    continue;
	}
	if (current < 0)
	    return 0;
	if (current == best && best < 4) {	/* names can have more words */
	    size_t have = strlen(out);

	    if (have + wl + 2 > size)
		return 0;
	    if (have)
		out[have++] = ' ';
	    memcpy(out + have, w, wl);
	    out[have + wl] = '\0';
	}
	n++;
    }
    return *out != '\0';
}

static unsigned int hashChars(const char *s, unsigned int cpp, unsigned int mask)
{
    unsigned int h = 0;

    while (cpp--)
	h = h * 31 + (unsigned char) *s++;
    return (h ^ (h >> 11)) & mask;
}

Image *xpixmapLoad(Display *Disp, int Scrn, unsigned char *data, int datalen, RGBColor *bg)
{
    Reader r;
    const char *s;
    size_t len;
    char head[128], name[128];
    unsigned int width, height, ncolors, cpp, depth, size, i, x, y;
    unsigned int *table = NULL;
    Key *key = NULL;
    Image *image = NULL;
    unsigned char *out;

    r.p = (const char *) data;
    r.end = r.p + (datalen > 0 ? datalen : 0);

    if (!(s = nextString(&r, &len)) || len >= sizeof head)
	goto bad;
    memcpy(head, s, len);
    head[len] = '\0';
    if (sscanf(head, "%u %u %u %u", &width, &height, &ncolors, &cpp) != 4
	|| width < 1 || width > MAX_SIDE || height < 1 || height > MAX_SIDE
	|| (long) width * height > MAX_PIXELS || cpp < 1 || cpp > MAX_CPP
	/* each colour and each line of pixels must be in the file */
	|| ncolors < 1 || ncolors > (unsigned int) datalen / cpp
	|| width > (unsigned int) datalen / cpp / height)
	goto bad;

    for (depth = 1; depth < 24 && (1U << depth) < ncolors; depth++)
	;
    for (size = 16; size < ncolors && size < 65536; size *= 2)
	;
    key = (Key *) malloc(ncolors * sizeof *key);
    table = (unsigned int *) calloc(size, sizeof *table);
    if (!key || !table || (1U << depth) < ncolors)
	goto bad;
    image = newRGBImage(width, height, depth);
    image->rgb.used = ncolors;

    for (i = 0; i < ncolors; i++) {
	XColor c;
	unsigned int h;

	if (!(s = nextString(&r, &len)) || len < cpp)
	    goto bad;
	h = hashChars(s, cpp, size - 1);
	key[i].chars = s;
	key[i].next = table[h];
	table[h] = i + 1;

	c.red = c.green = c.blue = 0;
	if (findColor(s + cpp, len - cpp, name, sizeof name)) {
	    if (!strcasecmp(name, "None") && bg) {	/* transparent */
		c.red = bg->red;
		c.green = bg->green;
		c.blue = bg->blue;
	    } else if (!XParseColor(Disp, DefaultColormap(Disp, Scrn), name, &c))
		c.red = c.green = c.blue = 0;
	}
	image->rgb.red[i] = c.red;
	image->rgb.green[i] = c.green;
	image->rgb.blue[i] = c.blue;
    }

    out = image->data;
    for (y = 0; y < height; y++) {
	const char *last = NULL;
	unsigned int found = 0;

	if (!(s = nextString(&r, &len)) || len < (size_t) width * cpp)
	    goto bad;
	for (x = 0; x < width; x++, s += cpp, out += image->pixlen) {
	    if (!last || memcmp(s, last, cpp)) {	/* often the same as before */
		for (i = table[hashChars(s, cpp, size - 1)]; i; i = key[i - 1].next)
		    if (!memcmp(key[i - 1].chars, s, cpp))
			break;
		if (!i)
		    goto bad;
		found = i - 1;
		last = s;
	    }
	    valToMem(found, out, image->pixlen);
	}
    }
    free(key);
    free(table);
    return image;

bad:
    fprintf(stderr, "XPM image: not understood or damaged\n");
    free(key);
    free(table);
    if (image)
	freeImage(image);
    return NULL;
}
