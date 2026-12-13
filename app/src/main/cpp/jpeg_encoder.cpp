#include "jpeg_encoder.h"

#include <cmath>
#include <cstring>

namespace jpegenc {
namespace {

// ---------------------------------------------------------------
// 标准 JPEG 量化表（按质量缩放）
// ---------------------------------------------------------------
const uint8_t kLumaQuantBase[64] = {
    16, 11, 10, 16, 24, 40, 51, 61,
    12, 12, 14, 19, 26, 58, 60, 55,
    14, 13, 16, 24, 40, 57, 69, 56,
    14, 17, 22, 29, 51, 87, 80, 62,
    18, 22, 37, 56, 68, 109, 103, 77,
    24, 35, 55, 64, 81, 104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101,
    72, 92, 95, 98, 112, 100, 103, 99
};

const uint8_t kChromaQuantBase[64] = {
    17, 18, 24, 47, 99, 99, 99, 99,
    18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99,
    47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99
};

// ZigZag 顺序
const int kZigZag[64] = {
    0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63
};

// 标准 Huffman 表
struct HuffTable {
    uint8_t bits[17];
    uint8_t values[256];
};

const HuffTable kDcLuma = {
    {0, 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}
};

const HuffTable kDcChroma = {
    {0, 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}
};

const HuffTable kAcLuma = {
    {0, 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d},
    {
        0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06,
        0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08,
        0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72,
        0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
        0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45,
        0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
        0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
        0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
        0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
        0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6,
        0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9,
        0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
        0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4,
        0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa
    }
};

const HuffTable kAcChroma = {
    {0, 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77},
    {
        0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41,
        0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91,
        0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1,
        0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
        0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44,
        0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
        0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74,
        0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
        0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
        0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4,
        0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
        0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
        0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4,
        0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa
    }
};

// ---------------------------------------------------------------
// 位写入器
// ---------------------------------------------------------------
class BitWriter {
public:
    explicit BitWriter(std::vector<uint8_t> &out) : out_(out) {}

    void WriteBits(uint32_t value, int bits) {
        for (int i = bits - 1; i >= 0; --i) {
            bitBuffer_ = (bitBuffer_ << 1) | ((value >> i) & 1u);
            ++bitCount_;
            if (bitCount_ == 8) FlushByte();
        }
    }

    void WriteByteAligned(uint8_t byte) {
        FlushByte();
        out_.push_back(byte);
    }

    void Flush() {
        // 补 1 到字节边界
        while (bitCount_ != 0) {
            bitBuffer_ = (bitBuffer_ << 1) | 1u;
            ++bitCount_;
            if (bitCount_ == 8) FlushByte();
        }
    }

private:
    void FlushByte() {
        uint8_t byte = static_cast<uint8_t>(bitBuffer_ & 0xFF);
        out_.push_back(byte);
        // JPEG 字节填充：0xFF 后面必须跟 0x00
        if (byte == 0xFF) out_.push_back(0x00);
        bitBuffer_ = 0;
        bitCount_ = 0;
    }

    std::vector<uint8_t> &out_;
    uint32_t bitBuffer_ = 0;
    int bitCount_ = 0;
};

// ---------------------------------------------------------------
// Huffman 编码表（由 bits/values 预生成）
// ---------------------------------------------------------------
struct HuffEnc {
    // code[value] = 码字, size[value] = 码长
    uint16_t code[256] {};
    uint8_t size[256] {};
    bool valid[256] {};

    void Build(const HuffTable &table) {
        // 标准 JPEG Huffman 码表生成：
        //   code = 0
        //   for len in 1..16:
        //       for i in 0..bits[len]-1: 分配 code++, size=len
        //       code <<= 1        <-- 每层长度结束后左移一次
        uint32_t nextCode = 0;
        int valueIndex = 0;
        for (int len = 1; len <= 16; ++len) {
            for (int i = 0; i < table.bits[len]; ++i) {
                uint8_t v = table.values[valueIndex++];
                code[v] = static_cast<uint16_t>(nextCode);
                size[v] = static_cast<uint8_t>(len);
                valid[v] = true;
                ++nextCode;
            }
            nextCode <<= 1;
        }
    }
};

void BuildEncoders(HuffEnc &dcLuma, HuffEnc &acLuma, HuffEnc &dcChroma, HuffEnc &acChroma) {
    static bool built = false;
    static HuffEnc sDcL, sAcL, sDcC, sAcC;

    if (!built) {
        sDcL.Build(kDcLuma);
        sAcL.Build(kAcLuma);
        sDcC.Build(kDcChroma);
        sAcC.Build(kAcChroma);
        built = true;
    }
    dcLuma = sDcL;
    acLuma = sAcL;
    dcChroma = sDcC;
    acChroma = sAcC;
}

// ---------------------------------------------------------------
// DCT + 量化
// ---------------------------------------------------------------
void ForwardDct(const float in[64], float out[64]) {
    // 分离式 8x8 DCT（先列后行）
    static const float kCos[8][8] = {
        {0.353553f, 0.353553f, 0.353553f, 0.353553f, 0.353553f, 0.353553f, 0.353553f, 0.353553f},
        {0.490393f, 0.415735f, 0.277785f, 0.097545f, -0.097545f, -0.277785f, -0.415735f, -0.490393f},
        {0.461940f, 0.191342f, -0.191342f, -0.461940f, -0.461940f, -0.191342f, 0.191342f, 0.461940f},
        {0.415735f, -0.097545f, -0.490393f, -0.277785f, 0.277785f, 0.490393f, 0.097545f, -0.415735f},
        {0.353553f, -0.353553f, -0.353553f, 0.353553f, 0.353553f, -0.353553f, -0.353553f, 0.353553f},
        {0.277785f, -0.490393f, 0.097545f, 0.415735f, -0.415735f, -0.097545f, 0.490393f, -0.277785f},
        {0.191342f, -0.461940f, 0.461940f, -0.191342f, -0.191342f, 0.461940f, -0.461940f, 0.191342f},
        {0.097545f, -0.277785f, 0.415735f, -0.490393f, 0.490393f, -0.415735f, 0.277785f, -0.097545f}
    };

    float temp[64];

    // 行变换
    for (int y = 0; y < 8; ++y) {
        for (int u = 0; u < 8; ++u) {
            float sum = 0;
            for (int x = 0; x < 8; ++x) sum += in[y * 8 + x] * kCos[u][x];
            temp[y * 8 + u] = sum;
        }
    }

    // 列变换
    for (int u = 0; u < 8; ++u) {
        for (int v = 0; v < 8; ++v) {
            float sum = 0;
            for (int y = 0; y < 8; ++y) sum += temp[y * 8 + u] * kCos[v][y];
            out[v * 8 + u] = sum;
        }
    }
}

void BuildQuantTable(const uint8_t base[64], int quality, uint8_t out[64]) {
    int q = quality;
    if (q < 1) q = 1;
    if (q > 100) q = 100;
    int scale = (q < 50) ? (5000 / q) : (200 - q * 2);

    for (int i = 0; i < 64; ++i) {
        int v = (base[i] * scale + 50) / 100;
        if (v < 1) v = 1;
        if (v > 255) v = 255;
        out[i] = static_cast<uint8_t>(v);
    }
}

// ---------------------------------------------------------------
// 熵编码一个块
// ---------------------------------------------------------------
void EncodeBlock(BitWriter &bw, const float block[64], const uint8_t quant[64],
                 int &prevDc, const HuffEnc &dcTable, const HuffEnc &acTable) {
    // DCT + 量化 + zigzag
    float dct[64];
    ForwardDct(block, dct);

    int32_t coeffs[64];
    for (int i = 0; i < 64; ++i) {
        int32_t v = static_cast<int32_t>(std::lround(dct[kZigZag[i]] / static_cast<float>(quant[i])));
        coeffs[i] = v;
    }

    // ---- DC ----
    int32_t diff = coeffs[0] - prevDc;
    prevDc = coeffs[0];

    int dcCategory = 0;
    int32_t absDiff = diff < 0 ? -diff : diff;
    while (absDiff) {
        ++dcCategory;
        absDiff >>= 1;
    }
    if (dcCategory > 11) dcCategory = 11;

    bw.WriteBits(dcTable.code[dcCategory], dcTable.size[dcCategory]);
    if (dcCategory > 0) {
        uint32_t bits = static_cast<uint32_t>(diff);
        if (diff < 0) bits = static_cast<uint32_t>(diff - 1) & ((1u << dcCategory) - 1);
        bw.WriteBits(bits, dcCategory);
    }

    // ---- AC ----
    int run = 0;
    for (int i = 1; i < 64; ++i) {
        if (coeffs[i] == 0) {
            ++run;
            continue;
        }

        while (run > 15) {
            bw.WriteBits(acTable.code[0xF0], acTable.size[0xF0]);   // ZRL
            run -= 16;
        }

        int category = 0;
        int32_t absValue = coeffs[i] < 0 ? -coeffs[i] : coeffs[i];
        while (absValue) {
            ++category;
            absValue >>= 1;
        }
        // 基线 AC 的幅度类别上限是 10；超出说明量化后系数异常（画质参数过低），
        // 强制夹到 ±1023 再算类别，避免写入与类别不匹配的比特。
        if (category > 10) {
            const int32_t limit = (1 << 10) - 1;
            coeffs[i] = coeffs[i] > 0 ? limit : -limit;
            category = 10;
        }

        int symbol = (run << 4) | category;
        bw.WriteBits(acTable.code[symbol], acTable.size[symbol]);

        // 负值用 one's complement 编码（低位取反）
        uint32_t bits = static_cast<uint32_t>(coeffs[i]);
        if (coeffs[i] < 0) {
            bits = static_cast<uint32_t>(coeffs[i] - 1) & ((1u << category) - 1u);
        }
        bw.WriteBits(bits, category);

        run = 0;
    }

    if (run > 0) {
        bw.WriteBits(acTable.code[0x00], acTable.size[0x00]);   // EOB
    }
}

void WriteSegment(std::vector<uint8_t> &out, uint8_t marker, const uint8_t *data, int len) {
    out.push_back(0xFF);
    out.push_back(marker);
    out.push_back(static_cast<uint8_t>((len + 2) >> 8));
    out.push_back(static_cast<uint8_t>((len + 2) & 0xFF));
    if (data && len > 0) out.insert(out.end(), data, data + len);
}

}   // namespace

// ---------------------------------------------------------------
// 对外接口
// ---------------------------------------------------------------

bool EncodeYCbCr(const uint8_t *y, const uint8_t *cb, const uint8_t *cr,
                 int width, int height, int quality, std::vector<uint8_t> &out) {
    if (y == nullptr || cb == nullptr || cr == nullptr) return false;
    if (width <= 0 || height <= 0) return false;
    if (width % 8 != 0 || height % 8 != 0) return false;   // 简化：要求 8 对齐

    out.clear();
    out.reserve(static_cast<size_t>(width) * height / 4 + 1024);

    // ---- SOI ----
    out.push_back(0xFF);
    out.push_back(0xD8);

    // ---- APP0 (JFIF) ----
    static const uint8_t kApp0[14] = {
        'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0
    };
    WriteSegment(out, 0xE0, kApp0, sizeof(kApp0));

    // ---- DQT ----
    uint8_t lumaQuant[64];
    uint8_t chromaQuant[64];
    BuildQuantTable(kLumaQuantBase, quality, lumaQuant);
    BuildQuantTable(kChromaQuantBase, quality, chromaQuant);

    {
        std::vector<uint8_t> dqt;
        dqt.push_back(0x00);   // 表 0（亮度）
        dqt.insert(dqt.end(), lumaQuant, lumaQuant + 64);
        dqt.push_back(0x01);   // 表 1（色度）
        dqt.insert(dqt.end(), chromaQuant, chromaQuant + 64);
        WriteSegment(out, 0xDB, dqt.data(), static_cast<int>(dqt.size()));
    }

    // ---- SOF0 ----
    {
        std::vector<uint8_t> sof;
        sof.push_back(8);                              // 精度
        sof.push_back(static_cast<uint8_t>(height >> 8));
        sof.push_back(static_cast<uint8_t>(height & 0xFF));
        sof.push_back(static_cast<uint8_t>(width >> 8));
        sof.push_back(static_cast<uint8_t>(width & 0xFF));
        sof.push_back(3);                              // 3 个分量
        sof.push_back(1); sof.push_back(0x11); sof.push_back(0);   // Y: 1x1, 表0
        sof.push_back(2); sof.push_back(0x11); sof.push_back(1);   // Cb
        sof.push_back(3); sof.push_back(0x11); sof.push_back(1);   // Cr
        WriteSegment(out, 0xC0, sof.data(), static_cast<int>(sof.size()));
    }

    // ---- DHT ----
    auto writeHuffTable = [&](uint8_t classId, const HuffTable &t) {
        std::vector<uint8_t> dht;
        dht.push_back(classId);
        dht.insert(dht.end(), t.bits + 1, t.bits + 17);

        int count = 0;
        for (int i = 1; i <= 16; ++i) count += t.bits[i];
        dht.insert(dht.end(), t.values, t.values + count);
        WriteSegment(out, 0xC4, dht.data(), static_cast<int>(dht.size()));
    };
    writeHuffTable(0x00, kDcLuma);
    writeHuffTable(0x10, kAcLuma);
    writeHuffTable(0x01, kDcChroma);
    writeHuffTable(0x11, kAcChroma);

    // ---- SOS ----
    {
        static const uint8_t kSos[10] = {
            3,                    // 分量数
            1, 0x00,              // Y : 表 0/0
            2, 0x11,              // Cb: 表 1/1
            3, 0x11,              // Cr: 表 1/1
            0, 63, 0              // 谱选择
        };
        WriteSegment(out, 0xDA, kSos, sizeof(kSos));
    }

    // ---- 熵编码 ----
    HuffEnc dcL, acL, dcC, acC;
    BuildEncoders(dcL, acL, dcC, acC);

    BitWriter bw(out);
    int prevDcY = 0, prevDcCb = 0, prevDcCr = 0;

    float block[64];
    for (int by = 0; by < height; by += 8) {
        for (int bx = 0; bx < width; bx += 8) {
            // Y
            for (int r = 0; r < 8; ++r) {
                for (int c2 = 0; c2 < 8; ++c2) {
                    int px = bx + c2;
                    int py = by + r;
                    block[r * 8 + c2] = static_cast<float>(y[py * width + px]) - 128.0f;
                }
            }
            EncodeBlock(bw, block, lumaQuant, prevDcY, dcL, acL);

            // Cb
            for (int r = 0; r < 8; ++r) {
                for (int c2 = 0; c2 < 8; ++c2) {
                    int px = bx + c2;
                    int py = by + r;
                    block[r * 8 + c2] = static_cast<float>(cb[py * width + px]) - 128.0f;
                }
            }
            EncodeBlock(bw, block, chromaQuant, prevDcCb, dcC, acC);

            // Cr
            for (int r = 0; r < 8; ++r) {
                for (int c2 = 0; c2 < 8; ++c2) {
                    int px = bx + c2;
                    int py = by + r;
                    block[r * 8 + c2] = static_cast<float>(cr[py * width + px]) - 128.0f;
                }
            }
            EncodeBlock(bw, block, chromaQuant, prevDcCr, dcC, acC);
        }
    }

    bw.Flush();

    // ---- EOI ----
    out.push_back(0xFF);
    out.push_back(0xD9);

    return true;
}

bool EncodeYuy2(const uint8_t *src, int width, int height, int quality, std::vector<uint8_t> &out) {
    if (src == nullptr || width <= 0 || height <= 0) return false;
    if (width % 2 != 0) return false;

    const size_t pixelCount = static_cast<size_t>(width) * height;
    std::vector<uint8_t> y(pixelCount), cb(pixelCount), cr(pixelCount);

    for (int row = 0; row < height; ++row) {
        const uint8_t *line = src + static_cast<size_t>(row) * width * 2;
        for (int x = 0; x < width; x += 2) {
            const uint8_t y0 = line[x * 2 + 0];
            const uint8_t u  = line[x * 2 + 1];
            const uint8_t y1 = line[x * 2 + 2];
            const uint8_t v  = line[x * 2 + 3];

            const size_t i0 = static_cast<size_t>(row) * width + x;
            y[i0] = y0;
            y[i0 + 1] = y1;
            cb[i0] = u;
            cb[i0 + 1] = u;
            cr[i0] = v;
            cr[i0 + 1] = v;
        }
    }

    return EncodeYCbCr(y.data(), cb.data(), cr.data(), width, height, quality, out);
}

bool EncodeNv12(const uint8_t *src, int width, int height, int quality, std::vector<uint8_t> &out) {
    if (src == nullptr || width <= 0 || height <= 0) return false;

    const size_t pixelCount = static_cast<size_t>(width) * height;
    const uint8_t *yPlane = src;
    const uint8_t *uvPlane = src + pixelCount;

    std::vector<uint8_t> cb(pixelCount), cr(pixelCount);

    for (int row = 0; row < height; ++row) {
        for (int x = 0; x < width; ++x) {
            const int uvRow = row / 2;
            const int uvCol = (x / 2) * 2;
            const uint8_t *uv = uvPlane + static_cast<size_t>(uvRow) * width + uvCol;
            const size_t i = static_cast<size_t>(row) * width + x;
            cb[i] = uv[0];
            cr[i] = uv[1];
        }
    }

    return EncodeYCbCr(yPlane, cb.data(), cr.data(), width, height, quality, out);
}

bool EncodeNv21(const uint8_t *src, int width, int height, int quality, std::vector<uint8_t> &out) {
    if (src == nullptr || width <= 0 || height <= 0) return false;

    const size_t pixelCount = static_cast<size_t>(width) * height;
    const uint8_t *yPlane = src;
    const uint8_t *vuPlane = src + pixelCount;

    std::vector<uint8_t> cb(pixelCount), cr(pixelCount);

    for (int row = 0; row < height; ++row) {
        for (int x = 0; x < width; ++x) {
            const int uvRow = row / 2;
            const int uvCol = (x / 2) * 2;
            const uint8_t *vu = vuPlane + static_cast<size_t>(uvRow) * width + uvCol;
            const size_t i = static_cast<size_t>(row) * width + x;
            cb[i] = vu[1];
            cr[i] = vu[0];
        }
    }

    return EncodeYCbCr(yPlane, cb.data(), cr.data(), width, height, quality, out);
}

}   // namespace jpegenc
