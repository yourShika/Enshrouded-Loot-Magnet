#include "catalog/zstd_decoder.h"

#include <algorithm>
#include <cstring>
#include <memory>

#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace LootCatalog
{
    namespace
    {
        constexpr std::size_t kMaxBlock = 128 * 1024;
        constexpr int kMaxHuffmanBits = 11;
        constexpr int kMaxFseLog = 9;
        constexpr int kMaxFseSymbols = 53;               // match length codes 0..52

        // Index of the highest set bit; value != 0.
        int HighestBit(std::uint32_t value)
        {
            unsigned long index = 0;
            _BitScanReverse(&index, value);
            return static_cast<int>(index);
        }

        std::uint32_t Little(const std::uint8_t* p, std::size_t bytes)
        {
            std::uint32_t value = 0;
            for (std::size_t i = 0; i < bytes; ++i)
                value |= static_cast<std::uint32_t>(p[i]) << (8 * i);
            return value;
        }

        // The unread rest of the input.
        struct Input
        {
            const std::uint8_t* p;
            std::size_t left;

            bool Take(std::size_t bytes, const std::uint8_t*& at)
            {
                if (bytes > left)
                    return false;
                at = p;
                p += bytes;
                left -= bytes;
                return true;
            }
        };

        // A bit stream that is read from its end. The highest set bit of the last byte marks the start.
        // Bits in front of the first byte read as 0 and make Position() negative.
        class BackwardBits
        {
        public:
            bool Open(const std::uint8_t* data, std::size_t size)
            {
                if (size == 0 || data[size - 1] == 0)
                    return false;
                m_data = data;
                m_size = size;
                m_position = static_cast<std::int64_t>(size - 1) * 8 + HighestBit(data[size - 1]);
                return true;
            }

            std::int64_t Position() const { return m_position; }
            void Skip(int count) { m_position -= count; }

            // The next `count` (0..32) bits, still unread.
            std::uint32_t Peek(int count) const
            {
                const std::int64_t start = m_position - count;
                if (start >= 0)
                    return static_cast<std::uint32_t>(Bits(start) & ((1ull << count) - 1));
                if (m_position <= 0)
                    return 0;
                return static_cast<std::uint32_t>((Bits(0) & ((1ull << m_position) - 1)) << -start);
            }

            std::uint32_t Read(int count)
            {
                const std::uint32_t value = Peek(count);
                Skip(count);
                return value;
            }

        private:
            // At least 57 bits from bit `start` upwards, 0 behind the end.
            std::uint64_t Bits(std::int64_t start) const
            {
                const std::size_t byte = static_cast<std::size_t>(start >> 3);
                std::uint64_t value = 0;
                std::memcpy(&value, m_data + byte, (std::min)(m_size - byte, sizeof(value)));
                return value >> (start & 7);
            }

            const std::uint8_t* m_data = nullptr;
            std::size_t m_size = 0;
            std::int64_t m_position = 0;
        };

        struct FseTable
        {
            struct Entry { std::uint16_t base; std::uint8_t symbol, bits; };
            Entry entries[1 << kMaxFseLog];
            int log = 0;
            bool valid = false;

            void SetSingle(std::uint8_t symbol)
            {
                entries[0] = Entry{ 0, symbol, 0 };
                log = 0;
                valid = true;
            }

            // The counts (-1 = "less than one") must add up to 1 << tableLog.
            bool Build(const std::int16_t* counts, int symbols, int tableLog)
            {
                const std::uint32_t size = 1u << tableLog, step = (size >> 1) + (size >> 3) + 3;
                std::uint32_t next[kMaxFseSymbols] = {}, high = size, at = 0;
                for (int s = 0; s < symbols; ++s)
                    if (counts[s] == -1)
                    {
                        entries[--high].symbol = static_cast<std::uint8_t>(s);
                        next[s] = 1;
                    }
                for (int s = 0; s < symbols; ++s)
                {
                    if (counts[s] <= 0)
                        continue;
                    next[s] = static_cast<std::uint32_t>(counts[s]);
                    for (int i = 0; i < counts[s]; ++i)
                    {
                        entries[at].symbol = static_cast<std::uint8_t>(s);
                        do
                            at = (at + step) & (size - 1);
                        while (at >= high);
                    }
                }
                if (at != 0)
                    return false;
                for (std::uint32_t i = 0; i < size; ++i)
                {
                    const std::uint32_t state = next[entries[i].symbol]++;
                    const int bits = tableLog - HighestBit(state);
                    entries[i].bits = static_cast<std::uint8_t>(bits);
                    entries[i].base = static_cast<std::uint16_t>((state << bits) - size);
                }
                log = tableLog;
                valid = true;
                return true;
            }

            // Reads the counts in front of `in` and builds the table.
            bool Read(Input& in, int maxLog, int maxSymbols)
            {
                std::size_t position = 0;                // in bits
                const auto peek = [&](int count) {
                    std::uint32_t value = 0;
                    const std::size_t byte = position >> 3;
                    if (byte < in.left)
                        value = Little(in.p + byte, (std::min)(in.left - byte, std::size_t{ 4 }));
                    return (value >> (position & 7)) & ((1u << count) - 1);
                };
                const int tableLog = static_cast<int>(peek(4)) + 5;
                position += 4;
                if (tableLog > maxLog)
                    return false;
                std::int16_t counts[kMaxFseSymbols] = {};
                int remaining = 1 << tableLog, symbol = 0;
                while (remaining > 0 && symbol < maxSymbols)
                {
                    // Values below `limit` need one bit less.
                    const int bits = HighestBit(static_cast<std::uint32_t>(remaining + 1)) + 1;
                    const int limit = (1 << bits) - 1 - (remaining + 1), low = (1 << (bits - 1)) - 1;
                    int value = static_cast<int>(peek(bits));
                    position += bits;
                    if ((value & low) < limit)
                    {
                        value &= low;
                        --position;
                    }
                    else if (value > low)
                        value -= limit;
                    const int count = value - 1;
                    remaining -= count < 0 ? 1 : count;
                    counts[symbol++] = static_cast<std::int16_t>(count);
                    if (count != 0)
                        continue;
                    for (std::uint32_t zeros = 3; zeros == 3;)
                    {
                        zeros = peek(2);
                        position += 2;
                        symbol += static_cast<int>(zeros);
                        if (symbol > maxSymbols)
                            return false;
                    }
                }
                const std::uint8_t* unused = nullptr;
                return remaining == 0 && in.Take((position + 7) >> 3, unused) && Build(counts, symbol, tableLog);
            }
        };

        struct FseState
        {
            const FseTable* table = nullptr;
            std::uint32_t state = 0;

            void Open(const FseTable& from, BackwardBits& bits)
            {
                table = &from;
                state = bits.Read(from.log);
            }
            std::uint8_t Symbol() const { return table->entries[state].symbol; }
            void Next(BackwardBits& bits)
            {
                const FseTable::Entry& entry = table->entries[state];
                state = entry.base + bits.Read(entry.bits);
            }
        };

        struct HuffmanTable
        {
            struct Entry { std::uint8_t symbol, bits; };
            Entry entries[1 << kMaxHuffmanBits];
            int log = 0;                                 // 0 = no table yet

            bool Read(Input& in)
            {
                std::uint8_t weights[256] = {};
                int count = 0;
                const std::uint8_t *header = nullptr, *data = nullptr;
                if (!in.Take(1, header))
                    return false;
                if (*header >= 128)
                {
                    count = *header - 127;
                    if (!in.Take(static_cast<std::size_t>(count + 1) / 2, data))
                        return false;
                    for (int i = 0; i < count; ++i)
                        weights[i] = (i & 1) == 0 ? data[i / 2] >> 4 : data[i / 2] & 15;
                }
                else if (!in.Take(*header, data) || !ReadCompressedWeights(Input{ data, *header }, weights, count))
                    return false;

                // The weight of the last symbol is what is missing to a power of two.
                std::uint32_t sum = 0;
                for (int i = 0; i < count; ++i)
                {
                    if (weights[i] > kMaxHuffmanBits)
                        return false;
                    sum += (1u << weights[i]) >> 1;
                }
                if (sum == 0)
                    return false;
                const int tableLog = HighestBit(sum) + 1;
                const std::uint32_t rest = (1u << tableLog) - sum;
                if (tableLog > kMaxHuffmanBits || (rest & (rest - 1)) != 0)
                    return false;
                weights[count++] = static_cast<std::uint8_t>(HighestBit(rest) + 1);

                std::uint32_t at = 0;
                for (int weight = 1; weight <= tableLog; ++weight)
                    for (int symbol = 0; symbol < count; ++symbol)
                        if (weights[symbol] == weight)
                            for (std::uint32_t i = 0; i < 1u << (weight - 1); ++i)
                                entries[at++] = Entry{ static_cast<std::uint8_t>(symbol), static_cast<std::uint8_t>(tableLog + 1 - weight) };
                log = tableLog;
                return true;
            }

            bool Decode(const std::uint8_t* data, std::size_t size, std::uint8_t* out, std::size_t count) const
            {
                BackwardBits bits;
                if (!bits.Open(data, size))
                    return false;
                for (std::size_t i = 0; i < count; ++i)
                {
                    const Entry entry = entries[bits.Peek(log)];
                    bits.Skip(entry.bits);
                    out[i] = entry.symbol;
                }
                return bits.Position() == 0;
            }

        private:
            // Two states take turns until the stream has run out. At most 255 weights.
            static bool ReadCompressedWeights(Input in, std::uint8_t* weights, int& count)
            {
                FseTable table;
                BackwardBits bits;
                if (!table.Read(in, 6, kMaxHuffmanBits + 1) || !bits.Open(in.p, in.left))
                    return false;
                FseState states[2];
                states[0].Open(table, bits);
                states[1].Open(table, bits);
                if (bits.Position() < 0)
                    return false;
                for (int turn = 0; count < 254; turn ^= 1)
                {
                    weights[count++] = states[turn].Symbol();
                    states[turn].Next(bits);
                    if (bits.Position() < 0)
                    {
                        weights[count++] = states[turn ^ 1].Symbol();
                        return true;
                    }
                }
                return false;
            }
        };

        struct LengthCode { std::uint32_t base; std::uint8_t bits; };
        constexpr LengthCode kLiteralLengths[36] = { { 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 0 }, { 4, 0 }, { 5, 0 }, { 6, 0 }, { 7, 0 }, { 8, 0 }, { 9, 0 },
            { 10, 0 }, { 11, 0 }, { 12, 0 }, { 13, 0 }, { 14, 0 }, { 15, 0 }, { 16, 1 }, { 18, 1 }, { 20, 1 }, { 22, 1 }, { 24, 2 }, { 28, 2 }, { 32, 3 },
            { 40, 3 }, { 48, 4 }, { 64, 6 }, { 128, 7 }, { 256, 8 }, { 512, 9 }, { 1024, 10 }, { 2048, 11 }, { 4096, 12 }, { 8192, 13 }, { 16384, 14 },
            { 32768, 15 }, { 65536, 16 } };
        constexpr LengthCode kMatchLengths[53] = { { 3, 0 }, { 4, 0 }, { 5, 0 }, { 6, 0 }, { 7, 0 }, { 8, 0 }, { 9, 0 }, { 10, 0 }, { 11, 0 }, { 12, 0 },
            { 13, 0 }, { 14, 0 }, { 15, 0 }, { 16, 0 }, { 17, 0 }, { 18, 0 }, { 19, 0 }, { 20, 0 }, { 21, 0 }, { 22, 0 }, { 23, 0 }, { 24, 0 }, { 25, 0 },
            { 26, 0 }, { 27, 0 }, { 28, 0 }, { 29, 0 }, { 30, 0 }, { 31, 0 }, { 32, 0 }, { 33, 0 }, { 34, 0 }, { 35, 1 }, { 37, 1 }, { 39, 1 }, { 41, 1 },
            { 43, 2 }, { 47, 2 }, { 51, 3 }, { 59, 3 }, { 67, 4 }, { 83, 4 }, { 99, 5 }, { 131, 7 }, { 259, 8 }, { 515, 9 }, { 1027, 10 }, { 2051, 11 },
            { 4099, 12 }, { 8195, 13 }, { 16387, 14 }, { 32771, 15 }, { 65539, 16 } };

        constexpr std::int16_t kDefaultLiteralLengths[36] = { 4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1,
            -1, -1, -1, -1 };
        constexpr std::int16_t kDefaultMatchLengths[53] = { 1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
            1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1 };
        constexpr std::int16_t kDefaultOffsets[29] = { 1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1 };

        class Decoder
        {
        public:
            Decoder(std::uint8_t* out, std::size_t outSize) : m_out(out), m_outSize(outSize) {}

            bool Frame(Input in)
            {
                static constexpr std::size_t kDictionaryBytes[4] = { 0, 1, 2, 4 };
                const std::uint8_t *head = nullptr, *field = nullptr;
                if (!in.Take(5, head) || Little(head, 4) != 0xFD2FB528)
                    return false;
                // Not a uint8_t: for `descriptor & 3` below the compiler then took one of two instructions at
                // random, and the DLL was not the same every time.
                const std::uint32_t descriptor = head[4];
                const bool singleSegment = (descriptor & 0x20) != 0;
                if ((descriptor & 0x08) != 0 || (!singleSegment && !in.Take(1, field)))   // reserved bit; window size
                    return false;
                const std::size_t dictionaryBytes = kDictionaryBytes[descriptor & 3];
                if (!in.Take(dictionaryBytes, field) || Little(field, dictionaryBytes) != 0)
                    return false;
                const int sizeFlag = descriptor >> 6;
                const std::size_t sizeBytes = sizeFlag == 0 ? (singleSegment ? 1 : 0) : std::size_t{ 1 } << sizeFlag;
                if (!in.Take(sizeBytes, field))
                    return false;
                if (sizeBytes != 0)
                {
                    std::uint64_t size = Little(field, (std::min)(sizeBytes, std::size_t{ 4 }));
                    if (sizeBytes == 8)
                        size |= static_cast<std::uint64_t>(Little(field + 4, 4)) << 32;
                    if (size + (sizeBytes == 2 ? 256 : 0) != m_outSize)
                        return false;
                }
                for (bool last = false; !last;)
                {
                    const std::uint8_t* header = nullptr;
                    if (!in.Take(3, header))
                        return false;
                    const std::uint32_t value = Little(header, 3);
                    last = (value & 1) != 0;
                    if (!Block((value >> 1) & 3, value >> 3, in))
                        return false;
                }
                const std::size_t checksumBytes = (descriptor & 0x04) != 0 ? 4 : 0;
                return in.left == checksumBytes && m_done == m_outSize;
            }

        private:
            bool Block(std::uint32_t type, std::size_t size, Input& in)
            {
                const std::uint8_t* data = nullptr;
                if (size > kMaxBlock || type == 3 || !in.Take(type == 1 ? 1 : size, data))
                    return false;
                if (type == 2)
                    return Compressed(Input{ data, size });
                if (size > m_outSize - m_done)
                    return false;
                if (type == 0)
                    std::memcpy(m_out + m_done, data, size);
                else
                    std::memset(m_out + m_done, *data, size);
                m_done += size;
                return true;
            }

            // Sets m_literals to the literals of this block.
            bool Literals(Input& in)
            {
                if (in.left == 0)
                    return false;
                const int type = *in.p & 3, format = (*in.p >> 2) & 3;
                const std::uint8_t *header = nullptr, *data = nullptr;
                if (type < 2)                            // stored, or one byte repeated
                {
                    const std::size_t bytes = (format & 1) == 0 ? 1 : format == 1 ? 2 : 3;
                    if (!in.Take(bytes, header))
                        return false;
                    const std::size_t size = Little(header, bytes) >> (bytes == 1 ? 3 : 4);
                    if (size > kMaxBlock || !in.Take(type == 0 ? size : 1, data))
                        return false;
                    if (type == 1)
                    {
                        std::memset(m_buffer, *data, size);
                        data = m_buffer;
                    }
                    m_literals = Input{ data, size };
                    return true;
                }
                const std::size_t bytes = format < 2 ? 3 : static_cast<std::size_t>(format) + 2;
                if (!in.Take(bytes, header))
                    return false;
                const int sizeBits = format < 2 ? 10 : format == 2 ? 14 : 18;
                const std::uint64_t value = (Little(header, 4 < bytes ? 4 : bytes) | (bytes == 5 ? static_cast<std::uint64_t>(header[4]) << 32 : 0)) >> 4;
                const std::size_t size = static_cast<std::size_t>(value & ((1u << sizeBits) - 1));
                const std::size_t packed = static_cast<std::size_t>((value >> sizeBits) & ((1u << sizeBits) - 1));
                if (size > kMaxBlock || !in.Take(packed, data))
                    return false;
                Input streams{ data, packed };
                if (type == 2 ? !m_huffman.Read(streams) : m_huffman.log == 0)
                    return false;
                m_literals = Input{ m_buffer, size };
                if (format == 0)
                    return m_huffman.Decode(streams.p, streams.left, m_buffer, size);
                const std::uint8_t* jumps = nullptr;
                const std::size_t quarter = (size + 3) / 4;
                if (!streams.Take(6, jumps) || quarter * 3 > size)
                    return false;
                for (int i = 0; i < 4; ++i)
                {
                    const std::size_t length = i < 3 ? Little(jumps + 2 * i, 2) : streams.left;
                    if (!streams.Take(length, data) || !m_huffman.Decode(data, length, m_buffer + quarter * i, i < 3 ? quarter : size - 3 * quarter))
                        return false;
                }
                return true;
            }

            static bool Table(FseTable& table, int mode, Input& in, const std::int16_t* defaults, int defaultSymbols, int defaultLog, int maxLog, int maxSymbols)
            {
                const std::uint8_t* symbol = nullptr;
                switch (mode)
                {
                case 0:
                    return table.Build(defaults, defaultSymbols, defaultLog);
                case 1:
                    if (!in.Take(1, symbol) || *symbol >= maxSymbols)
                        return false;
                    table.SetSingle(*symbol);
                    return true;
                case 2:
                    return table.Read(in, maxLog, maxSymbols);
                default:
                    return table.valid;                  // the one of the block before
                }
            }

            bool Compressed(Input in)
            {
                const std::uint8_t *head = nullptr, *more = nullptr;
                const std::size_t blockStart = m_done;
                if (!Literals(in) || !in.Take(1, head))
                    return false;
                std::uint32_t sequences = *head;
                if (sequences == 255)
                {
                    if (!in.Take(2, more))
                        return false;
                    sequences = Little(more, 2) + 0x7F00;
                }
                else if (sequences >= 128)
                {
                    if (!in.Take(1, more))
                        return false;
                    sequences = ((sequences - 128) << 8) + *more;
                }
                if (sequences == 0)
                    return in.left == 0 && Copy(m_literals.left, 0, 0) && m_done - blockStart <= kMaxBlock;

                const std::uint8_t* modes = nullptr;
                if (!in.Take(1, modes) || (*modes & 3) != 0 ||
                    !Table(m_literalLengths, *modes >> 6, in, kDefaultLiteralLengths, 36, 6, 9, 36) ||
                    !Table(m_offsets, (*modes >> 4) & 3, in, kDefaultOffsets, 29, 5, 8, 32) ||
                    !Table(m_matchLengths, (*modes >> 2) & 3, in, kDefaultMatchLengths, 53, 6, 9, 53))
                    return false;
                BackwardBits bits;
                if (!bits.Open(in.p, in.left))
                    return false;
                FseState literalLength, offset, matchLength;
                literalLength.Open(m_literalLengths, bits);
                offset.Open(m_offsets, bits);
                matchLength.Open(m_matchLengths, bits);
                while (sequences-- != 0)
                {
                    const int offsetBits = offset.Symbol();
                    const LengthCode& matchCode = kMatchLengths[matchLength.Symbol()];
                    const LengthCode& literalCode = kLiteralLengths[literalLength.Symbol()];
                    const std::uint64_t offsetValue = (1ull << offsetBits) + bits.Read(offsetBits);
                    const std::size_t match = matchCode.base + bits.Read(matchCode.bits);
                    const std::size_t literals = literalCode.base + bits.Read(literalCode.bits);
                    if (sequences != 0)
                    {
                        literalLength.Next(bits);
                        matchLength.Next(bits);
                        offset.Next(bits);
                    }
                    if (bits.Position() < 0 || !Copy(literals, match, Distance(offsetValue, literals == 0)) || m_done - blockStart > kMaxBlock)
                        return false;
                }
                return bits.Position() == 0 && Copy(m_literals.left, 0, 0) && m_done - blockStart <= kMaxBlock;
            }

            // The match distance; the values 1 to 3 mean one of the last three. 0 is never valid.
            std::uint64_t Distance(std::uint64_t value, bool noLiterals)
            {
                std::uint64_t distance = value - 3;
                std::uint64_t index = 3;
                if (value <= 3)
                {
                    index = value - 1 + (noLiterals ? 1 : 0);
                    distance = index < 3 ? m_recent[index] : m_recent[0] - 1;
                }
                if (index == 0)
                    return distance;
                if (index > 1)
                    m_recent[2] = m_recent[1];
                m_recent[1] = m_recent[0];
                m_recent[0] = distance;
                return distance;
            }

            // `literals` bytes from the literals, then `match` bytes from `distance` back.
            bool Copy(std::size_t literals, std::size_t match, std::uint64_t distance)
            {
                const std::uint8_t* from = nullptr;
                if (literals > m_outSize - m_done || match > m_outSize - m_done - literals || !m_literals.Take(literals, from))
                    return false;
                std::memcpy(m_out + m_done, from, literals);
                m_done += literals;
                if (match == 0)
                    return true;
                if (distance == 0 || distance > m_done)
                    return false;
                std::uint8_t* const to = m_out + m_done;
                const std::uint8_t* const back = to - distance;
                if (distance >= match)
                    std::memcpy(to, back, match);
                else
                    for (std::size_t i = 0; i < match; ++i)
                        to[i] = back[i];
                m_done += match;
                return true;
            }

            std::uint8_t* m_out;
            std::size_t m_outSize;
            std::size_t m_done = 0;
            Input m_literals{ nullptr, 0 };
            std::uint64_t m_recent[3] = { 1, 4, 8 };
            HuffmanTable m_huffman;
            FseTable m_literalLengths, m_offsets, m_matchLengths;
            std::uint8_t m_buffer[kMaxBlock];
        };
    }

    bool DecodeZstd(const std::uint8_t* in, std::size_t inSize, std::uint8_t* out, std::size_t outSize)
    {
        return std::make_unique<Decoder>(out, outSize)->Frame(Input{ in, inSize });
    }
}
