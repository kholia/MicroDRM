#include "dream_tiny_inflate.h"

#include <string.h>

enum { MAX_BITS = 15, MAX_LIT_CODES = 288, MAX_DIST_CODES = 32 };

typedef struct {
  const uint8_t *next;
  const uint8_t *end;
  unsigned bits;
  unsigned bit_count;
} BitReader;

typedef struct {
  uint16_t count[MAX_BITS + 1];
  uint16_t symbol[MAX_LIT_CODES];
} Huffman;

typedef struct {
  Huffman lit;
  Huffman dist;
  uint8_t lengths[MAX_LIT_CODES + MAX_DIST_CODES];
} InflateWorkspace;

static int read_bits(BitReader *reader, unsigned count, unsigned *value) {
  unsigned result = 0;
  unsigned shift = 0;
  while (count != 0) {
    if (reader->bit_count == 0) {
      if (reader->next == reader->end)
        return -1;
      reader->bits = *reader->next++;
      reader->bit_count = 8;
    }
    const unsigned take = count < reader->bit_count ? count : reader->bit_count;
    const unsigned mask = (1u << take) - 1u;
    result |= (reader->bits & mask) << shift;
    reader->bits >>= take;
    reader->bit_count -= take;
    count -= take;
    shift += take;
  }
  *value = result;
  return 0;
}

static int build_huffman(Huffman *huffman, const uint8_t *lengths,
                         unsigned symbols) {
  uint16_t offsets[MAX_BITS + 1];
  int remaining = 1;
  unsigned length;
  unsigned symbol;

  memset(huffman->count, 0, sizeof(huffman->count));
  for (symbol = 0; symbol < symbols; ++symbol) {
    if (lengths[symbol] > MAX_BITS)
      return -1;
    ++huffman->count[lengths[symbol]];
  }
  if (huffman->count[0] == symbols)
    return 0;
  for (length = 1; length <= MAX_BITS; ++length) {
    remaining = (remaining << 1) - huffman->count[length];
    if (remaining < 0)
      return -1;
  }

  offsets[1] = 0;
  for (length = 1; length < MAX_BITS; ++length)
    offsets[length + 1] = offsets[length] + huffman->count[length];
  for (symbol = 0; symbol < symbols; ++symbol) {
    if (lengths[symbol] != 0)
      huffman->symbol[offsets[lengths[symbol]]++] = (uint16_t)symbol;
  }
  return 0;
}

static int decode_symbol(BitReader *reader, const Huffman *huffman) {
  unsigned code = 0;
  unsigned first = 0;
  unsigned index = 0;
  unsigned length;
  for (length = 1; length <= MAX_BITS; ++length) {
    unsigned bit;
    if (read_bits(reader, 1, &bit) != 0)
      return -1;
    code |= bit;
    if (code < first + huffman->count[length])
      return huffman->symbol[index + code - first];
    index += huffman->count[length];
    first = (first + huffman->count[length]) << 1;
    code <<= 1;
  }
  return -1;
}

static int fixed_tables(InflateWorkspace *workspace) {
  unsigned i;
  for (i = 0; i <= 143; ++i) workspace->lengths[i] = 8;
  for (; i <= 255; ++i) workspace->lengths[i] = 9;
  for (; i <= 279; ++i) workspace->lengths[i] = 7;
  for (; i < MAX_LIT_CODES; ++i) workspace->lengths[i] = 8;
  if (build_huffman(&workspace->lit, workspace->lengths, MAX_LIT_CODES) != 0)
    return -1;
  memset(workspace->lengths, 5, MAX_DIST_CODES);
  return build_huffman(&workspace->dist, workspace->lengths, MAX_DIST_CODES);
}

static int dynamic_tables(BitReader *reader, InflateWorkspace *workspace) {
  static const uint8_t order[19] = {
      16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
  uint8_t code_lengths[19] = {0};
  Huffman code_table;
  unsigned hlit, hdist, hclen;
  unsigned i;

  if (read_bits(reader, 5, &hlit) != 0 ||
      read_bits(reader, 5, &hdist) != 0 ||
      read_bits(reader, 4, &hclen) != 0)
    return -1;
  hlit += 257;
  hdist += 1;
  hclen += 4;
  if (hlit > 286 || hdist > MAX_DIST_CODES)
    return -1;
  for (i = 0; i < hclen; ++i) {
    unsigned value;
    if (read_bits(reader, 3, &value) != 0)
      return -1;
    code_lengths[order[i]] = (uint8_t)value;
  }
  if (build_huffman(&code_table, code_lengths, 19) != 0)
    return -1;

  i = 0;
  while (i < hlit + hdist) {
    const int symbol = decode_symbol(reader, &code_table);
    unsigned repeat = 1;
    uint8_t value;
    if (symbol < 0)
      return -1;
    if (symbol <= 15) {
      value = (uint8_t)symbol;
    } else if (symbol == 16) {
      unsigned extra;
      if (i == 0 || read_bits(reader, 2, &extra) != 0)
        return -1;
      repeat = extra + 3;
      value = workspace->lengths[i - 1];
    } else if (symbol == 17) {
      unsigned extra;
      if (read_bits(reader, 3, &extra) != 0)
        return -1;
      repeat = extra + 3;
      value = 0;
    } else if (symbol == 18) {
      unsigned extra;
      if (read_bits(reader, 7, &extra) != 0)
        return -1;
      repeat = extra + 11;
      value = 0;
    } else {
      return -1;
    }
    if (repeat > hlit + hdist - i)
      return -1;
    while (repeat-- != 0)
      workspace->lengths[i++] = value;
  }
  if (workspace->lengths[256] == 0 ||
      build_huffman(&workspace->lit, workspace->lengths, hlit) != 0 ||
      build_huffman(&workspace->dist, workspace->lengths + hlit, hdist) != 0)
    return -1;
  return 0;
}

static int inflate_codes(BitReader *reader, InflateWorkspace *workspace,
                         uint8_t *output, size_t capacity, size_t *produced) {
  static const uint16_t length_base[29] = {
      3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
  static const uint8_t length_extra[29] = {
      0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
      2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  static const uint16_t distance_base[30] = {
      1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
      193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
      6145, 8193, 12289, 16385, 24577};
  static const uint8_t distance_extra[30] = {
      0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
      6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

  for (;;) {
    const int symbol = decode_symbol(reader, &workspace->lit);
    if (symbol < 0)
      return -1;
    if (symbol < 256) {
      if (*produced == capacity)
        return -1;
      output[(*produced)++] = (uint8_t)symbol;
    } else if (symbol == 256) {
      return 0;
    } else {
      unsigned length_index;
      unsigned distance_symbol;
      unsigned extra = 0;
      size_t length;
      size_t distance;
      if (symbol > 285)
        return -1;
      length_index = (unsigned)symbol - 257;
      if (read_bits(reader, length_extra[length_index], &extra) != 0)
        return -1;
      length = length_base[length_index] + extra;
      {
        const int decoded_distance = decode_symbol(reader, &workspace->dist);
        if (decoded_distance < 0 || decoded_distance > 29)
          return -1;
        distance_symbol = (unsigned)decoded_distance;
      }
      if (read_bits(reader, distance_extra[distance_symbol], &extra) != 0)
        return -1;
      distance = distance_base[distance_symbol] + extra;
      if (distance > *produced || length > capacity - *produced)
        return -1;
      while (length-- != 0) {
        output[*produced] = output[*produced - distance];
        ++*produced;
      }
    }
  }
}

int dream_tiny_inflate_raw(uint8_t *output, size_t output_capacity,
                           size_t *output_size, const uint8_t *input,
                           size_t input_size) {
  BitReader reader;
  InflateWorkspace workspace;
  size_t produced = 0;
  unsigned final_block = 0;

  if (output == NULL || output_size == NULL || input == NULL)
    return -1;
  reader.next = input;
  reader.end = input + input_size;
  reader.bits = 0;
  reader.bit_count = 0;
  /* Dynamic blocks always replace this mandatory end-of-block entry. */
  workspace.lengths[256] = 0;

  while (!final_block) {
    unsigned block_type;
    if (read_bits(&reader, 1, &final_block) != 0 ||
        read_bits(&reader, 2, &block_type) != 0)
      return -1;
    if (block_type == 0) {
      unsigned length;
      unsigned complement;
      reader.bits = 0;
      reader.bit_count = 0;
      if ((size_t)(reader.end - reader.next) < 4)
        return -1;
      length = (unsigned)reader.next[0] | ((unsigned)reader.next[1] << 8);
      complement = (unsigned)reader.next[2] | ((unsigned)reader.next[3] << 8);
      reader.next += 4;
      if ((length ^ 0xffffu) != complement ||
          (size_t)(reader.end - reader.next) < length ||
          length > output_capacity - produced)
        return -1;
      memcpy(output + produced, reader.next, length);
      produced += length;
      reader.next += length;
    } else if (block_type == 1 || block_type == 2) {
      if ((block_type == 1 ? fixed_tables(&workspace)
                           : dynamic_tables(&reader, &workspace)) != 0 ||
          inflate_codes(&reader, &workspace, output, output_capacity,
                        &produced) != 0)
        return -1;
    } else {
      return -1;
    }
  }
  *output_size = produced;
  return 0;
}
