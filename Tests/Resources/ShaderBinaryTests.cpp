#include <gtest/gtest.h>
#include "ShaderBinary.h"

namespace
{
bool ReadShaderPayload(void* data, size_t bytes, uint32_t& payload, FSLMetadata* metadata = nullptr)
{
    FileStream stream = {};
    if (!OpenStreamFromMemory(data, bytes, FileModeRead, false, &stream))
    {
        return false;
    }
    uint32_t   size = 0;
    const bool ok =
        SeekShaderByteCode(stream, size, metadata) && size == sizeof(payload) && ReadFromStream(&stream, &payload, size) == size;
    CloseStream(&stream);
    return ok;
}
} // namespace

TEST(ShaderBinaryTest, ByteCodeUsesAlignedScratchSpaceAndReleasesOverflow)
{
    const MemoryTrackingStats before = GetMemoryTrackingStats();
    {
        ShaderByteCodeBuffer storage;
        uint8_t* const       first = (uint8_t*)storage.Allocate(1);
        EXPECT_EQ((uintptr_t)first % ShaderByteCodeBuffer::Alignment, 0u);
        EXPECT_EQ(storage.Allocate(ShaderByteCodeBuffer::StackSize - ShaderByteCodeBuffer::Alignment),
                  first + ShaderByteCodeBuffer::Alignment);
        EXPECT_EQ(GetMemoryTrackingStats().TotalAllocationCount, before.TotalAllocationCount);

        void* const overflow = storage.Allocate(1);
        ASSERT_NE(overflow, nullptr);
        EXPECT_EQ((uintptr_t)overflow % ShaderByteCodeBuffer::Alignment, 0u);
        EXPECT_NE(storage.Allocate(ShaderByteCodeBuffer::StackSize + 1), nullptr);
        if (before.TrackingEnabled)
        {
            EXPECT_EQ(GetMemoryTrackingStats().LiveAllocationCount, before.LiveAllocationCount + 2);
        }
    }
    EXPECT_EQ(GetMemoryTrackingStats().LiveAllocationCount, before.LiveAllocationCount);
    EXPECT_EQ(GetMemoryTrackingStats().LiveRequestedBytes, before.LiveRequestedBytes);
}

TEST(ShaderBinaryTest, ReadsRawByteCodeAndSelectsDefaultDerivative)
{
    uint32_t raw = 0x43425844;
    uint32_t payload = 0;
    ASSERT_TRUE(ReadShaderPayload(&raw, sizeof(raw), payload));
    EXPECT_EQ(payload, raw);

    FSLHeader        header = { .magic = { '@', 'F', 'S', 'L' }, .derivativeCount = 2, .metadata = { .numThreadsPerGroup = { 32, 1, 1 } } };
    constexpr size_t offset = sizeof(header) + 2 * sizeof(FSLDerivative);
    FSLDerivative    entries[] = { { .Hash = 1, .offset = offset, .Size = 4 }, { .offset = offset + 4, .Size = 4 } };
    uint8_t          bytes[offset + 8] = {};
    memcpy(bytes, &header, sizeof(header));
    memcpy(bytes + sizeof(header), entries, sizeof(entries));
    memcpy(bytes + offset + 4, &raw, sizeof(raw));
    FSLMetadata metadata = {};
    payload = 0;
    ASSERT_TRUE(ReadShaderPayload(bytes, sizeof(bytes), payload, &metadata));
    EXPECT_EQ(payload, raw);
    EXPECT_EQ(metadata.numThreadsPerGroup[0], 32u);

    entries[1].Hash = 2;
    memcpy(bytes + sizeof(header), entries, sizeof(entries));
    EXPECT_FALSE(ReadShaderPayload(bytes, sizeof(bytes), payload));
}

TEST(ShaderBinaryTest, RejectsTruncatedTablesAndInvalidByteCodeRanges)
{
    FSLHeader        header = { .magic = { '@', 'F', 'S', 'L' }, .derivativeCount = 1 };
    constexpr size_t offset = sizeof(header) + sizeof(FSLDerivative);
    uint8_t          bytes[offset + 4] = {};
    uint32_t         payload = 0;
    const auto       accepts = [&](uint32_t count, uint64_t start, uint64_t size, size_t length)
    {
        header.derivativeCount = count;
        const FSLDerivative entry = { .Hash = 1, .offset = start, .Size = size };
        memcpy(bytes, &header, sizeof(header));
        memcpy(bytes + sizeof(header), &entry, sizeof(entry));
        FileStream stream = {};
        if (!OpenStreamFromMemory(bytes, length, FileModeRead, false, &stream))
        {
            return false;
        }
        const bool valid = SeekShaderByteCode(stream, payload, nullptr);
        CloseStream(&stream);
        return valid;
    };
    EXPECT_TRUE(accepts(1, offset, 4, sizeof(bytes)));
    EXPECT_FALSE(accepts(1, offset, 4, sizeof(header) - 1));
    EXPECT_FALSE(accepts(1, offset, 4, offset - 1));
    EXPECT_FALSE(accepts(0, offset, 4, sizeof(bytes)));
    EXPECT_FALSE(accepts(UINT32_MAX, offset, 4, sizeof(bytes)));
    EXPECT_FALSE(accepts(1, offset - 1, 4, sizeof(bytes)));
    EXPECT_FALSE(accepts(1, offset, 4, sizeof(bytes) - 1));
    EXPECT_FALSE(accepts(1, UINT64_MAX, 4, sizeof(bytes)));
    EXPECT_FALSE(accepts(1, offset, UINT64_MAX, sizeof(bytes)));
    EXPECT_FALSE(accepts(1, offset, 0, sizeof(bytes)));
}
