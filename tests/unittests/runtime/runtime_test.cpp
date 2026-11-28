#include "joyeer/runtime.h"
#include "joyeer/native.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <random>
#include <vector>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <sys/resource.h>
#endif

namespace {

TEST(RuntimeTest, ArrayHandleMatchesTheLibraryThreeWordABI) {
    EXPECT_EQ(sizeof(void*), 8u);
    EXPECT_EQ(sizeof(JoyeerArray), 24u);
    EXPECT_EQ(alignof(JoyeerArray), 8u);
    EXPECT_EQ(offsetof(JoyeerArray, data), 0u);
    EXPECT_EQ(offsetof(JoyeerArray, count), 8u);
    EXPECT_EQ(offsetof(JoyeerArray, capacity), 16u);
}

TEST(NativeBufferTest, CopiesBinaryBuffersAndStringListsWithRuntimeOwnership) {
    const auto baseline = joyeer_runtime_active_allocations();
    const uint8_t data[] {0, 255, 65};
    JoyeerArray bytes {};
    joyeer_native_bytes_init(&bytes);
    joyeer_native_bytes_assign(&bytes, data, 3);
    EXPECT_EQ(bytes.count, 3);
    EXPECT_EQ(std::memcmp(bytes.data, data, 3), 0);
    joyeer_native_bytes_assign(&bytes, static_cast<const uint8_t*>(bytes.data), bytes.count);
    JoyeerString name {};
    joyeer_native_string_assign(&name, data, 3);
    JoyeerArray names {};
    joyeer_native_strings_init(&names);
    joyeer_native_strings_assign(&names, &name, 1);
    joyeer_string_destroy_abi(&name);
    JoyeerArray copy {};
    joyeer_array_clone_abi(&copy, names.data, names.count);
    joyeer_array_destroy_abi(&names);
    const auto* copied = static_cast<const JoyeerString*>(copy.data);
    EXPECT_EQ(copied->count, 3);
    EXPECT_EQ(std::memcmp(copied->data, data, 3), 0);
    joyeer_array_destroy_abi(&copy);
    joyeer_array_destroy_abi(&bytes);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline);
}

int cloneCount = 0;
int destroyCount = 0;

JoyeerString view(const std::string& value) {
    return JoyeerString {
        reinterpret_cast<const uint8_t*>(value.data()),
        static_cast<int64_t>(value.size()),
    };
}

JoyeerString owned(const std::string& value) {
    JoyeerString result {};
    const auto source = view(value);
    joyeer_string_clone_abi(&result, source.data, source.count);
    return result;
}

void cloneString(void* destination, const void* source) {
    ++cloneCount;
    const auto* value = static_cast<const JoyeerString*>(source);
    joyeer_string_clone_abi(
            static_cast<JoyeerString*>(destination),
            value->data,
            value->count);
}

void destroyString(void* value) {
    ++destroyCount;
    joyeer_string_destroy_abi(static_cast<JoyeerString*>(value));
}

// The runtime's by-value and element-access conveniences are not part of its
// ABI: generated code uses the flat `_abi` functions and checks bounds inline.
// These helpers express the same operations over that ABI.
JoyeerString concatStrings(JoyeerString left, JoyeerString right) {
    JoyeerString result {};
    joyeer_string_concat_abi(&result, left.data, left.count, right.data, right.count);
    return result;
}

bool stringsEqual(JoyeerString left, JoyeerString right) {
    return joyeer_string_equal_abi(left.data, left.count, right.data, right.count);
}

int64_t compareStrings(JoyeerString left, JoyeerString right) {
    return joyeer_string_compare_abi(left.data, left.count, right.data, right.count);
}


JoyeerArray createArray(const void* values, int64_t count, int64_t elementSize) {
    JoyeerArray result {};
    joyeer_array_create_owned_abi(&result, values, count, elementSize, nullptr, nullptr);
    return result;
}

template <typename T>
T* arrayAt(const JoyeerArray& array, int64_t index) {
    EXPECT_GE(index, 0);
    EXPECT_LT(index, array.count);
    return static_cast<T*>(array.data) + index;
}

JoyeerDictionary createDictionary(
        const void* entries, int64_t count, int64_t keySize, int64_t valueSize,
        int64_t entrySize, int64_t valueOffset, int32_t keyKind) {
    JoyeerDictionary result {};
    joyeer_dictionary_create_owned_abi(
            &result, entries, count, keySize, valueSize, entrySize, valueOffset, keyKind,
            nullptr, nullptr, nullptr, nullptr);
    return result;
}

void* dictionaryAt(
        const JoyeerDictionary& dictionary, const void* key, int64_t keySize, int32_t keyKind) {
    return joyeer_dictionary_at_abi(dictionary.data, dictionary.count, key, keySize, keyKind);
}

TEST(RuntimeTest, ConcatenatesComparesAndIndexesStrings) {
    const std::string left = "Joy";
    const std::string right = "eer";
    auto joined = concatStrings(view(left), view(right));

    ASSERT_EQ(joined.count, 6);
    EXPECT_EQ(std::memcmp(joined.data, "Joyeer", 6), 0);
    EXPECT_TRUE(stringsEqual(joined, view(std::string("Joyeer"))));
    EXPECT_LT(compareStrings(view(left), view(right)), 0);
    EXPECT_EQ(joined.data[3], static_cast<uint8_t>('e'));

    joyeer_string_destroy_abi(&joined);
    EXPECT_EQ(joined.data, nullptr);
    EXPECT_EQ(joined.count, 0);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, ClonesOwnedStringsIndependently) {
    const std::string sourceText = "owned";
    JoyeerString first {};
    joyeer_string_clone_abi(&first, view(sourceText).data, sourceText.size());
    JoyeerString second {};
    joyeer_string_clone_abi(&second, first.data, first.count);

    ASSERT_NE(first.data, second.data);
    ASSERT_EQ(first.count, second.count);
    EXPECT_EQ(std::memcmp(first.data, second.data, first.count), 0);
    static_cast<uint8_t*>(const_cast<uint8_t*>(second.data))[0] = 'O';
    EXPECT_EQ(first.data[0], static_cast<uint8_t>('o'));
    EXPECT_EQ(second.data[0], static_cast<uint8_t>('O'));

    joyeer_string_destroy_abi(&second);
    joyeer_string_destroy_abi(&first);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, ConvertsBytesToOwnedSingleByteStrings) {
    JoyeerString text {};
    joyeer_byte_to_string_abi(&text, static_cast<uint8_t>('J'));

    ASSERT_EQ(text.count, 1);
    EXPECT_EQ(text.data[0], static_cast<uint8_t>('J'));
    joyeer_string_destroy_abi(&text);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, CopiesIndexesAndMutatesArrays) {
    const std::array<int64_t, 3> source { 10, 20, 30 };
    auto array = createArray(
            source.data(),
            static_cast<int64_t>(source.size()),
            static_cast<int64_t>(sizeof(int64_t)));

    ASSERT_EQ(array.count, 3);
    auto* middle = arrayAt<int64_t>(array, 1);
    EXPECT_EQ(*middle, 20);
    *middle = 42;
    EXPECT_EQ(*arrayAt<int64_t>(array, 1), 42);

    joyeer_array_destroy_abi(&array);
    EXPECT_EQ(array.data, nullptr);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, AppendsTrivialElementsAndGrowsCapacity) {
    JoyeerArray array {};
    joyeer_array_create_owned_abi(
            &array,
            nullptr,
            0,
            sizeof(int64_t),
            nullptr,
            nullptr);

    for (int64_t value = 0; value < 17; ++value) {
        const int64_t appended = value * 3;
        joyeer_array_append_owned_abi(&array, &appended);
    }

    ASSERT_EQ(array.count, 17);
    EXPECT_GE(array.capacity, array.count);
    for (int64_t index = 0; index < array.count; ++index) {
        EXPECT_EQ(*arrayAt<int64_t>(array, index), index * 3);
    }
    joyeer_array_destroy_abi(&array);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, TakesAndRecursivelyDestroysAppendedOwnedElements) {
    cloneCount = 0;
    destroyCount = 0;
    JoyeerArray array {};
    joyeer_array_create_owned_abi(
            &array,
            nullptr,
            0,
            sizeof(JoyeerString),
            cloneString,
            destroyString);
    const auto first = owned(std::string("first"));
    const auto second = owned(std::string("second"));

    joyeer_array_append_owned_abi(&array, &first);
    joyeer_array_append_owned_abi(&array, &second);

    ASSERT_EQ(array.count, 2);
    EXPECT_EQ(cloneCount, 0);
    const auto* firstStored = arrayAt<JoyeerString>(array, 0);
    const auto* secondStored = arrayAt<JoyeerString>(array, 1);
    EXPECT_TRUE(stringsEqual(*firstStored, view(std::string("first"))));
    EXPECT_TRUE(stringsEqual(*secondStored, view(std::string("second"))));
    joyeer_array_destroy_abi(&array);
    EXPECT_EQ(destroyCount, 2);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, RemovesTheLastArrayElementWithoutDestroyingIt) {
    cloneCount = 0;
    destroyCount = 0;
    JoyeerArray array {};
    joyeer_array_create_owned_abi(
            &array, nullptr, 0, sizeof(JoyeerString), cloneString, destroyString);
    const auto first = owned(std::string("first"));
    const auto second = owned(std::string("second"));
    joyeer_array_append_owned_abi(&array, &first);
    joyeer_array_append_owned_abi(&array, &second);

    JoyeerString removed {};
    ASSERT_EQ(joyeer_array_remove_last_abi(&array, &removed), 1);
    EXPECT_EQ(array.count, 1);
    // The element moved out: nothing was cloned or destroyed, and the receiver owns it now.
    EXPECT_EQ(cloneCount, 0);
    EXPECT_EQ(destroyCount, 0);
    EXPECT_TRUE(stringsEqual(removed, view(std::string("second"))));
    joyeer_string_destroy_abi(&removed);

    ASSERT_EQ(joyeer_array_remove_last_abi(&array, &removed), 1);
    EXPECT_EQ(array.count, 0);
    joyeer_string_destroy_abi(&removed);

    // An empty array removes nothing and leaves the output alone.
    JoyeerString untouched {};
    EXPECT_EQ(joyeer_array_remove_last_abi(&array, &untouched), 0);
    EXPECT_EQ(untouched.data, nullptr);

    joyeer_array_destroy_abi(&array);
    EXPECT_EQ(destroyCount, 0);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

// `consume a.consumeEmpty()` frees an empty array's storage and leaves the handle inert; a
// non-empty array traps.
TEST(RuntimeTest, ConsumeEmptyFreesAnEmptyArrayAndTrapsOtherwise) {
    JoyeerArray array {};
    joyeer_array_create_owned_abi(&array, nullptr, 0, sizeof(int64_t), nullptr, nullptr);
    const int64_t value = 7;
    joyeer_array_append_owned_abi(&array, &value);
    ASSERT_EQ(joyeer_runtime_active_allocations(), 1);

    ASSERT_EXIT(
            {
                joyeer_array_consume_empty_abi(&array);
                std::exit(0);
            },
            ::testing::ExitedWithCode(1), "array not empty");

    int64_t removed = 0;
    ASSERT_EQ(joyeer_array_remove_last_abi(&array, &removed), 1);
    joyeer_array_consume_empty_abi(&array);
    EXPECT_EQ(array.data, nullptr);
    EXPECT_EQ(array.count, 0);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
    // The ended handle is inert: destroying it again changes nothing.
    joyeer_array_destroy_abi(&array);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, DeepClonesAndRecursivelyDestroysArrayElements) {
    cloneCount = 0;
    destroyCount = 0;
    std::array<JoyeerString, 2> source {
        owned(std::string("left")),
        owned(std::string("right")),
    };
    JoyeerArray first {};
    joyeer_array_create_owned_abi(
            &first,
            source.data(),
            source.size(),
            sizeof(JoyeerString),
            cloneString,
            destroyString);
    JoyeerArray second {};
    joyeer_array_clone_abi(&second, first.data, first.count);

    ASSERT_EQ(cloneCount, 2);
    auto* firstElement = arrayAt<JoyeerString>(first, 0);
    auto* secondElement = arrayAt<JoyeerString>(second, 0);
    ASSERT_NE(firstElement->data, secondElement->data);
    static_cast<uint8_t*>(const_cast<uint8_t*>(secondElement->data))[0] = 'L';
    EXPECT_EQ(firstElement->data[0], static_cast<uint8_t>('l'));

    joyeer_array_destroy_abi(&second);
    joyeer_array_destroy_abi(&first);
    EXPECT_EQ(destroyCount, 4);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

struct IntEntry {
    int64_t key;
    int64_t value;
};

TEST(RuntimeTest, LooksUpDictionaryValuesByPrimitiveKey) {
    const std::array<IntEntry, 2> entries { IntEntry { 1, 10 }, IntEntry { 2, 20 } };
    auto dictionary = createDictionary(
            entries.data(),
            entries.size(),
            sizeof(int64_t),
            sizeof(int64_t),
            sizeof(IntEntry),
            offsetof(IntEntry, value),
            JOYEER_DICTIONARY_KEY_INT);

    const int64_t key = 2;
    auto* value = static_cast<int64_t*>(dictionaryAt(
            dictionary,
            &key,
            sizeof(key),
            JOYEER_DICTIONARY_KEY_INT));
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, 20);
    *value = 99;
    EXPECT_EQ(entries[1].value, 20);

    joyeer_dictionary_destroy_abi(&dictionary);
    EXPECT_EQ(dictionary.data, nullptr);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

struct StringEntry {
    JoyeerString key;
    int64_t value;
};

struct OwnedStringEntry {
    JoyeerString key;
    JoyeerString value;
};

template <typename Key>
void expectDictionaryFind(
        const Key& storedKey,
        const Key& hitKey,
        const Key& missingKey,
        int32_t keyKind) {
    struct Entry {
        Key key;
        int64_t value;
    };
    const Entry entry { storedKey, 42 };
    auto dictionary = createDictionary(
            &entry, 1, sizeof(Key), sizeof(int64_t),
            sizeof(Entry), offsetof(Entry, value), keyKind);
    const auto allocations = joyeer_runtime_active_allocations();
    const auto* found = static_cast<const int64_t*>(joyeer_dictionary_find_abi(
            dictionary.data, dictionary.count, &hitKey, sizeof(Key), keyKind));
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(*found, 42);
    EXPECT_EQ(found, joyeer_dictionary_at_abi(
            dictionary.data, dictionary.count, &hitKey, sizeof(Key), keyKind));
    EXPECT_EQ(joyeer_dictionary_find_abi(
            dictionary.data, dictionary.count, &missingKey, sizeof(Key), keyKind), nullptr);
    EXPECT_EQ(dictionary.count, 1);
    EXPECT_EQ(joyeer_runtime_active_allocations(), allocations);
    joyeer_dictionary_destroy_abi(&dictionary);

    auto empty = createDictionary(
            nullptr, 0, sizeof(Key), sizeof(int64_t),
            sizeof(Entry), offsetof(Entry, value), keyKind);
    const auto emptyAllocations = joyeer_runtime_active_allocations();
    EXPECT_EQ(joyeer_dictionary_find_abi(
            empty.data, empty.count, &hitKey, sizeof(Key), keyKind), nullptr);
    EXPECT_EQ(joyeer_runtime_active_allocations(), emptyAllocations);
    joyeer_dictionary_destroy_abi(&empty);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, FindsPresentMissingAndEmptyIntegerDictionaryEntries) {
    expectDictionaryFind<int64_t>(2, 2, 3, JOYEER_DICTIONARY_KEY_INT);
}

TEST(RuntimeTest, FindsPresentMissingAndEmptyBooleanDictionaryEntries) {
    expectDictionaryFind<bool>(false, false, true, JOYEER_DICTIONARY_KEY_BOOL);
}

TEST(RuntimeTest, FindsPresentMissingAndEmptyByteDictionaryEntries) {
    expectDictionaryFind<uint8_t>(255, 255, 0, JOYEER_DICTIONARY_KEY_BYTE);
}

TEST(RuntimeTest, FindsPresentMissingAndEmptyStringDictionaryEntriesByContent) {
    const std::string stored("key\0suffix", 10);
    const std::string hit(stored);
    const std::string missing("key");
    ASSERT_NE(stored.data(), hit.data());
    expectDictionaryFind(view(stored), view(hit), view(missing), JOYEER_DICTIONARY_KEY_STRING);
}

TEST(RuntimeTest, FindsZeroSizedDictionaryValuesWithNonNullPresence) {
    const std::array<int64_t, 2> keys { 1, 2 };
    auto dictionary = createDictionary(
            keys.data(), keys.size(), sizeof(int64_t), 0,
            sizeof(int64_t), sizeof(int64_t), JOYEER_DICTIONARY_KEY_INT);
    const int64_t hit = 2;
    const int64_t missing = 3;
    auto* found = joyeer_dictionary_find_abi(
            dictionary.data, dictionary.count, &hit, sizeof(hit), JOYEER_DICTIONARY_KEY_INT);
    EXPECT_NE(found, nullptr);
    EXPECT_EQ(found, static_cast<uint8_t*>(dictionary.data) + sizeof(keys));
    EXPECT_EQ(found, dictionaryAt(
            dictionary, &hit, sizeof(hit), JOYEER_DICTIONARY_KEY_INT));
    EXPECT_EQ(joyeer_dictionary_find_abi(
            dictionary.data, dictionary.count, &missing, sizeof(missing),
            JOYEER_DICTIONARY_KEY_INT), nullptr);
    joyeer_dictionary_destroy_abi(&dictionary);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, FindsBorrowedStorageWithoutCloningOrConsumingDictionaryEntries) {
    cloneCount = 0;
    destroyCount = 0;
    const std::array<OwnedStringEntry, 2> entries {
        OwnedStringEntry { owned("key"), owned("value") },
        OwnedStringEntry { owned("other"), owned("unchanged") },
    };
    JoyeerDictionary dictionary {};
    joyeer_dictionary_create_owned_abi(
            &dictionary, entries.data(), entries.size(),
            sizeof(JoyeerString), sizeof(JoyeerString),
            sizeof(OwnedStringEntry), offsetof(OwnedStringEntry, value),
            JOYEER_DICTIONARY_KEY_STRING, cloneString, destroyString,
            cloneString, destroyString);
    auto key = owned("key");
    const auto originalData = dictionary.data;
    const auto allocations = joyeer_runtime_active_allocations();
    const auto* found = static_cast<const JoyeerString*>(joyeer_dictionary_find_abi(
            dictionary.data, dictionary.count, &key, sizeof(key),
            JOYEER_DICTIONARY_KEY_STRING));
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->data, entries[0].value.data);
    EXPECT_EQ(found, joyeer_dictionary_find_abi(
            dictionary.data, dictionary.count, &key, sizeof(key),
            JOYEER_DICTIONARY_KEY_STRING));
    const std::string missingText = "missing";
    const auto missing = view(missingText);
    EXPECT_EQ(joyeer_dictionary_find_abi(
            dictionary.data, dictionary.count, &missing, sizeof(missing),
            JOYEER_DICTIONARY_KEY_STRING), nullptr);
    EXPECT_EQ(cloneCount, 0);
    EXPECT_EQ(destroyCount, 0);
    EXPECT_EQ(dictionary.data, originalData);
    EXPECT_EQ(dictionary.count, 2);
    EXPECT_TRUE(stringsEqual(key, entries[0].key));
    EXPECT_EQ(joyeer_runtime_active_allocations(), allocations);

    JoyeerString result {};
    cloneString(&result, found);
    EXPECT_EQ(cloneCount, 1);
    EXPECT_NE(result.data, found->data);
    joyeer_dictionary_destroy_abi(&dictionary);
    EXPECT_TRUE(stringsEqual(result, view(std::string("value"))));
    EXPECT_EQ(destroyCount, 4);
    destroyString(&result);
    joyeer_string_destroy_abi(&key);
    EXPECT_EQ(destroyCount, 5);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeDeathTest, StrictDictionaryLookupStillTrapsForMissingAndEmptyEntries) {
    const IntEntry entry { 1, 42 };
    const int64_t missing = 2;
    for (const int64_t count : { 0, 1 }) {
        auto dictionary = createDictionary(
                &entry, count, sizeof(int64_t), sizeof(int64_t),
                sizeof(IntEntry), offsetof(IntEntry, value), JOYEER_DICTIONARY_KEY_INT);
        EXPECT_EQ(joyeer_dictionary_find_abi(
                dictionary.data, dictionary.count, &missing, sizeof(missing),
                JOYEER_DICTIONARY_KEY_INT), nullptr);
        EXPECT_DEATH(
                static_cast<void>(dictionaryAt(
                        dictionary, &missing, sizeof(missing), JOYEER_DICTIONARY_KEY_INT)),
                "dictionary key not found");
        EXPECT_DEATH(
                static_cast<void>(joyeer_dictionary_at_abi(
                        dictionary.data, dictionary.count, &missing, sizeof(missing),
                        JOYEER_DICTIONARY_KEY_INT)),
                "dictionary key not found");
        joyeer_dictionary_destroy_abi(&dictionary);
    }
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeDeathTest, DictionaryFindPreservesInvalidLookupDiagnostics) {
    const int64_t key = 1;
    auto dictionary = createDictionary(
            nullptr, 0, sizeof(int64_t), sizeof(int64_t),
            sizeof(IntEntry), offsetof(IntEntry, value), JOYEER_DICTIONARY_KEY_INT);
    for (const auto lookup : { joyeer_dictionary_find_abi, joyeer_dictionary_at_abi }) {
        EXPECT_DEATH(
                static_cast<void>(lookup(
                        nullptr, 0, &key, sizeof(key), JOYEER_DICTIONARY_KEY_INT)),
                "invalid dictionary lookup");
        EXPECT_DEATH(
                static_cast<void>(lookup(
                        dictionary.data, 0, nullptr, sizeof(key), JOYEER_DICTIONARY_KEY_INT)),
                "invalid dictionary lookup");
        EXPECT_DEATH(
                static_cast<void>(lookup(
                        dictionary.data, 0, &key, sizeof(bool), JOYEER_DICTIONARY_KEY_INT)),
                "dictionary key type mismatch");
        EXPECT_DEATH(
                static_cast<void>(lookup(
                        dictionary.data, 0, &key, sizeof(key), JOYEER_DICTIONARY_KEY_BOOL)),
                "dictionary key type mismatch");
    }
    joyeer_dictionary_destroy_abi(&dictionary);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, DictionaryConstructionMatchesInsertionForDuplicateKeys) {
    const std::array<IntEntry, 5> entries {
    IntEntry { 1, 10 }, IntEntry { 2, 30 }, IntEntry { 1, 20 },
    IntEntry { 3, 40 }, IntEntry { 2, 50 },
    };
    auto constructed = createDictionary(
        entries.data(), entries.size(), sizeof(int64_t), sizeof(int64_t),
        sizeof(IntEntry), offsetof(IntEntry, value), JOYEER_DICTIONARY_KEY_INT);
    auto inserted = createDictionary(
        nullptr, 0, sizeof(int64_t), sizeof(int64_t), sizeof(IntEntry),
        offsetof(IntEntry, value), JOYEER_DICTIONARY_KEY_INT);
    for (const auto& entry : entries) {
    auto key = entry.key;
    joyeer_dictionary_set_owned_abi(&inserted, &key, &entry.value);
    }
    EXPECT_EQ(constructed.count, 3);
    EXPECT_EQ(constructed.count, inserted.count);
    EXPECT_GE(constructed.capacity, constructed.count);
    for (const auto& expected : { IntEntry { 1, 20 }, IntEntry { 2, 50 }, IntEntry { 3, 40 } }) {
    const auto* constructedValue = static_cast<const int64_t*>(dictionaryAt(
        constructed, &expected.key, sizeof(expected.key), JOYEER_DICTIONARY_KEY_INT));
    const auto* insertedValue = static_cast<const int64_t*>(dictionaryAt(
        inserted, &expected.key, sizeof(expected.key), JOYEER_DICTIONARY_KEY_INT));
    EXPECT_EQ(*constructedValue, expected.value);
    EXPECT_EQ(*constructedValue, *insertedValue);
    }
    EXPECT_EQ(entries[0].value, 10);
    joyeer_dictionary_destroy_abi(&constructed);
    joyeer_dictionary_destroy_abi(&inserted);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, DestroysDuplicateOwnedDictionaryEntriesExactlyOnce) {
    cloneCount = 0;
    destroyCount = 0;
    const std::array<OwnedStringEntry, 4> entries {
    OwnedStringEntry { owned("key"), owned("first") },
    OwnedStringEntry { owned("key"), owned("second") },
        OwnedStringEntry { owned("other"), owned("kept") },
    OwnedStringEntry { owned("key"), owned("final") },
    };
    ASSERT_NE(entries[0].key.data, entries[1].key.data);
    JoyeerDictionary dictionary {};
    joyeer_dictionary_create_owned_abi(
        &dictionary, entries.data(), entries.size(), sizeof(JoyeerString), sizeof(JoyeerString),
        sizeof(OwnedStringEntry), offsetof(OwnedStringEntry, value), JOYEER_DICTIONARY_KEY_STRING,
        cloneString, destroyString, cloneString, destroyString);
    EXPECT_EQ(dictionary.count, 2);
    EXPECT_EQ(cloneCount, 0);
    EXPECT_EQ(destroyCount, 4);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 5);

    JoyeerDictionary clone {};
    joyeer_dictionary_clone_abi(&clone, dictionary.data, dictionary.count);
    EXPECT_EQ(clone.count, 2);
    EXPECT_EQ(cloneCount, 4);
    const std::string keyText = "key";
    const auto key = view(keyText);
    const auto* value = static_cast<const JoyeerString*>(dictionaryAt(
        dictionary, &key, sizeof(key), JOYEER_DICTIONARY_KEY_STRING));
    const auto* cloneValue = static_cast<const JoyeerString*>(dictionaryAt(
        clone, &key, sizeof(key), JOYEER_DICTIONARY_KEY_STRING));
    EXPECT_TRUE(stringsEqual(*value, view(std::string("final"))));
    EXPECT_NE(value->data, cloneValue->data);

    joyeer_dictionary_destroy_abi(&dictionary);
    EXPECT_EQ(destroyCount, 8);
    EXPECT_TRUE(stringsEqual(*cloneValue, view(std::string("final"))));
    const std::string otherText = "other";
    const auto otherKey = view(otherText);
    const auto* otherValue = static_cast<const JoyeerString*>(dictionaryAt(
        clone, &otherKey, sizeof(otherKey), JOYEER_DICTIONARY_KEY_STRING));
    EXPECT_TRUE(stringsEqual(*otherValue, view(std::string("kept"))));
    joyeer_dictionary_destroy_abi(&clone);
    EXPECT_EQ(destroyCount, 12);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeTest, LooksUpDictionaryValuesByStringKey) {
    const std::string name = "answer";
    const StringEntry entry { view(name), 42 };
    auto dictionary = createDictionary(
            &entry,
            1,
            sizeof(JoyeerString),
            sizeof(int64_t),
            sizeof(StringEntry),
            offsetof(StringEntry, value),
            JOYEER_DICTIONARY_KEY_STRING);

    const auto key = view(name);
    const auto* value = static_cast<const int64_t*>(dictionaryAt(
            dictionary,
            &key,
            sizeof(key),
            JOYEER_DICTIONARY_KEY_STRING));
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, 42);
    joyeer_dictionary_destroy_abi(&dictionary);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

    TEST(RuntimeTest, InsertsUpdatesAndGrowsDictionaryEntries) {
        JoyeerDictionary dictionary {};
        joyeer_dictionary_create_owned_abi(
            &dictionary,
            nullptr,
            0,
            sizeof(int64_t),
            sizeof(int64_t),
            sizeof(IntEntry),
            offsetof(IntEntry, value),
            JOYEER_DICTIONARY_KEY_INT,
            nullptr,
            nullptr,
            nullptr,
            nullptr);

        for (int64_t key = 0; key < 17; ++key) {
        const int64_t value = key * 10;
        joyeer_dictionary_set_owned_abi(&dictionary, &key, &value);
        }
        int64_t updatedKey = 5;
        const int64_t updatedValue = 999;
        joyeer_dictionary_set_owned_abi(&dictionary, &updatedKey, &updatedValue);

        EXPECT_EQ(dictionary.count, 17);
        EXPECT_GE(dictionary.capacity, dictionary.count);
        EXPECT_EQ(
            *static_cast<const int64_t*>(dictionaryAt(
                dictionary,
                &updatedKey,
                sizeof(updatedKey),
                JOYEER_DICTIONARY_KEY_INT)),
            updatedValue);
        joyeer_dictionary_destroy_abi(&dictionary);
        EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
    }

    TEST(RuntimeTest, TakesAndDestroysOwnedDictionaryInsertionsAndUpdates) {
        cloneCount = 0;
        destroyCount = 0;
        JoyeerDictionary dictionary {};
        joyeer_dictionary_create_owned_abi(
            &dictionary,
            nullptr,
            0,
            sizeof(JoyeerString),
            sizeof(JoyeerString),
            sizeof(OwnedStringEntry),
            offsetof(OwnedStringEntry, value),
            JOYEER_DICTIONARY_KEY_STRING,
            cloneString,
            destroyString,
            cloneString,
            destroyString);
        auto firstKey = owned(std::string("key"));
        auto firstValue = owned(std::string("first"));
        joyeer_dictionary_set_owned_abi(&dictionary, &firstKey, &firstValue);
        auto replacementKey = owned(std::string("key"));
        auto replacementValue = owned(std::string("second"));
        joyeer_dictionary_set_owned_abi(
            &dictionary,
            &replacementKey,
            &replacementValue);

        EXPECT_EQ(dictionary.count, 1);
        EXPECT_EQ(cloneCount, 0);
        EXPECT_EQ(destroyCount, 2);
        const std::string lookupText = "key";
        const auto lookupKey = view(lookupText);
        const auto* stored = static_cast<const JoyeerString*>(dictionaryAt(
            dictionary,
            &lookupKey,
            sizeof(lookupKey),
            JOYEER_DICTIONARY_KEY_STRING));
        EXPECT_TRUE(stringsEqual(*stored, view(std::string("second"))));

        joyeer_dictionary_destroy_abi(&dictionary);
        EXPECT_EQ(destroyCount, 4);
        EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
    }

TEST(RuntimeTest, DeepClonesAndRecursivelyDestroysDictionaryEntries) {
    cloneCount = 0;
    destroyCount = 0;
    const OwnedStringEntry entry {
        owned(std::string("key")),
        owned(std::string("value")),
    };
    JoyeerDictionary first {};
    joyeer_dictionary_create_owned_abi(
            &first,
            &entry,
            1,
            sizeof(JoyeerString),
            sizeof(JoyeerString),
            sizeof(OwnedStringEntry),
            offsetof(OwnedStringEntry, value),
            JOYEER_DICTIONARY_KEY_STRING,
            cloneString,
            destroyString,
            cloneString,
            destroyString);
    JoyeerDictionary second {};
    joyeer_dictionary_clone_abi(&second, first.data, first.count);

    ASSERT_EQ(cloneCount, 2);
    const std::string lookupKey = "key";
    const auto key = view(lookupKey);
    const auto* firstValue = static_cast<const JoyeerString*>(dictionaryAt(
            first,
            &key,
            sizeof(key),
            JOYEER_DICTIONARY_KEY_STRING));
    const auto* secondValue = static_cast<const JoyeerString*>(dictionaryAt(
            second,
            &key,
            sizeof(key),
            JOYEER_DICTIONARY_KEY_STRING));
    ASSERT_NE(firstValue->data, secondValue->data);

    joyeer_dictionary_destroy_abi(&second);
    joyeer_dictionary_destroy_abi(&first);
    EXPECT_EQ(destroyCount, 4);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

// Black-box coverage of the exported ABI. These tests name only functions that
// runtime.h declares (through the helpers above), so they hold for any
// compatible runtime provider.

std::string capturedStdout(void (*produce)()) {
    std::fflush(stdout);
    joyeer_stdout_flush();
    testing::internal::CaptureStdout();
    produce();
    std::fflush(stdout);
    joyeer_stdout_flush();
    auto text = testing::internal::GetCapturedStdout();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

TEST(RuntimeBlackBoxTest, PrintsIntegersBooleansAndBytesOnePerLine) {
    EXPECT_EQ(capturedStdout([] { joyeer_print_int(-42); }), "-42\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_int(std::numeric_limits<int64_t>::min()); }),
              "-9223372036854775808\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_uint(std::numeric_limits<uint64_t>::max()); }),
              "18446744073709551615\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_bool(true); }), "true\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_bool(false); }), "false\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_byte(255); }), "255\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_byte(0); }), "0\n");
}

TEST(RuntimeBlackBoxTest, PrintsDecimalAtEveryDigitCountBoundary) {
    EXPECT_EQ(capturedStdout([] { joyeer_print_int(0); }), "0\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_int(-1); }), "-1\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_int(std::numeric_limits<int64_t>::max()); }),
              "9223372036854775807\n");
    // capturedStdout takes a plain function, so the value travels in a static.
    static uint64_t printed;
    printed = 1;
    for (int digits = 1; digits <= 20; ++digits) {
        EXPECT_EQ(capturedStdout([] { joyeer_print_uint(printed); }), std::to_string(printed) + "\n");
        if (printed > 1) {
            --printed;
            EXPECT_EQ(capturedStdout([] { joyeer_print_uint(printed); }), std::to_string(printed) + "\n");
            ++printed;
        }
        if (printed > std::numeric_limits<uint64_t>::max() / 10) break;
        printed *= 10;
    }
}

TEST(RuntimeBlackBoxTest, PrintsFloatingPointWithNineAndSeventeenSignificantDigits) {
    EXPECT_EQ(capturedStdout([] { joyeer_print_float(1.5f); }), "1.5\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_float(0.1f); }), "0.100000001\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_double(0.1); }), "0.10000000000000001\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_double(1e300); }), "1.0000000000000001e+300\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_double(-0.0); }), "-0\n");
    EXPECT_EQ(capturedStdout([] { joyeer_print_double(100.0); }), "100\n");
}

// The oracle for the Joyeer formatter is the C library's own `%.<p>g`.
std::string cLibraryFormat(int precision, double value) {
    char text[64];
    const int count = std::snprintf(text, sizeof(text), "%.*g", precision, value);
    return std::string(text, static_cast<size_t>(count));
}

std::string joyeerFormat(int precision, double value) {
    char text[40];
    const auto count = joyeer_format_double_abi(text, precision, value);
    return std::string(text, static_cast<size_t>(count));
}

std::string joyeerFormat(int precision, float value) {
    char text[40];
    const auto count = joyeer_format_float_abi(text, precision, value);
    return std::string(text, static_cast<size_t>(count));
}

double doubleFromBits(uint64_t bits) {
    double value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

float floatFromBits(uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

TEST(RuntimeBlackBoxTest, FormatsSpecialAndBoundaryDoublesLikeTheCLibrary) {
    EXPECT_EQ(joyeerFormat(17, std::numeric_limits<double>::infinity()), "inf");
    EXPECT_EQ(joyeerFormat(17, -std::numeric_limits<double>::infinity()), "-inf");
    // Not-a-number has no sign in Joyeer output, whatever the C library prints.
    EXPECT_EQ(joyeerFormat(17, std::numeric_limits<double>::quiet_NaN()), "nan");
    EXPECT_EQ(joyeerFormat(17, -std::numeric_limits<double>::quiet_NaN()), "nan");
    EXPECT_EQ(joyeerFormat(9, std::numeric_limits<float>::quiet_NaN()), "nan");
    EXPECT_EQ(joyeerFormat(9, -std::numeric_limits<float>::infinity()), "-inf");
    EXPECT_EQ(joyeerFormat(17, 0.0), "0");
    EXPECT_EQ(joyeerFormat(17, -0.0), "-0");

    std::vector<double> values {
        1.0, -1.0, 0.1, 0.5, 0.3, 1.0 / 3.0, 2.0 / 3.0, 9.5, 99999999999999999.0, 1e15, 1e16, 1e17,
        1e21, 1e22, 1e23, 123456789012345678.0, 0.0001, 0.00001, 0.00009999999999999999,
        0.000099999999999999995, 9.999999999999999e22, 100.0, 12345.678, 5e-324, 2.2250738585072014e-308,
        2.225073858507201e-308, std::numeric_limits<double>::max(), std::numeric_limits<double>::min(),
        std::numeric_limits<double>::denorm_min(), std::numeric_limits<double>::epsilon(),
        // 2^-25 has 18 significant digits ending in 5: an exact tie at 17 digits.
        std::ldexp(1.0, -25), std::ldexp(3.0, -25), std::ldexp(1.0, -26), 0.5 + std::ldexp(1.0, -53),
    };
    for (int power = -1074; power <= 1023; ++power) values.push_back(std::ldexp(1.0, power));
    for (int power = -323; power <= 308; ++power) {
        values.push_back(std::strtod(("1e" + std::to_string(power)).c_str(), nullptr));
        values.push_back(std::strtod(("9.9999999999999999e" + std::to_string(power)).c_str(), nullptr));
    }
    for (const double value : values) {
        for (const double signedValue : {value, -value}) {
            for (int precision = 1; precision <= 17; ++precision) {
                ASSERT_EQ(joyeerFormat(precision, signedValue), cLibraryFormat(precision, signedValue))
                        << "precision " << precision << " value " << cLibraryFormat(17, signedValue);
            }
        }
    }
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeBlackBoxTest, FormatsRandomDoublesLikeTheCLibrary) {
    std::mt19937_64 random(0x6a6f79656572ULL);
    for (int sample = 0; sample < 100000; ++sample) {
        const double value = doubleFromBits(random());
        if (!std::isfinite(value)) continue;
        ASSERT_EQ(joyeerFormat(17, value), cLibraryFormat(17, value)) << cLibraryFormat(17, value);
        ASSERT_EQ(joyeerFormat(9, value), cLibraryFormat(9, value)) << cLibraryFormat(17, value);
    }
    // Values written in decimal, whose shortest form is short but exact form long.
    for (int sample = 0; sample < 50000; ++sample) {
        const auto digits = static_cast<int64_t>(random() % 100000000000ULL);
        const int power = static_cast<int>(random() % 80) - 40;
        const double value = std::strtod(
                (std::to_string(digits) + "e" + std::to_string(power)).c_str(), nullptr);
        ASSERT_EQ(joyeerFormat(17, value), cLibraryFormat(17, value)) << cLibraryFormat(17, value);
        ASSERT_EQ(joyeerFormat(6, value), cLibraryFormat(6, value)) << cLibraryFormat(17, value);
    }
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeBlackBoxTest, FormatsFloatsLikeTheCLibrary) {
    std::vector<float> values {
        1.0f, 0.1f, 0.5f, 16777216.0f, 16777217.0f, 3.4028235e38f, 1.17549435e-38f, 1.4012985e-45f,
        std::numeric_limits<float>::epsilon(), 1e-45f, 123456789.0f, 0.3f, 1.0f / 3.0f,
    };
    for (int power = -149; power <= 127; ++power) values.push_back(std::ldexp(1.0f, power));
    for (const float value : values) {
        for (const float signedValue : {value, -value}) {
            for (int precision : {1, 6, 9, 17}) {
                ASSERT_EQ(joyeerFormat(precision, signedValue),
                          cLibraryFormat(precision, static_cast<double>(signedValue)))
                        << "precision " << precision << " value " << cLibraryFormat(17, signedValue);
            }
        }
    }
    std::mt19937 random(12345);
    for (int sample = 0; sample < 100000; ++sample) {
        const float value = floatFromBits(random());
        if (!std::isfinite(value)) continue;
        ASSERT_EQ(joyeerFormat(9, value), cLibraryFormat(9, static_cast<double>(value)))
                << cLibraryFormat(17, value);
    }
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeBlackBoxDeathTest, FormattingRejectsAnInvalidPrecision) {
    char text[40];
    EXPECT_EXIT(joyeer_format_double_abi(text, 0, 1.0), testing::ExitedWithCode(1),
                "Joyeer runtime error: invalid floating-point precision");
    EXPECT_EXIT(joyeer_format_double_abi(text, 18, 1.0), testing::ExitedWithCode(1),
                "Joyeer runtime error: invalid floating-point precision");
}

TEST(RuntimeBlackBoxTest, PrintsStringBytesUntransformedWithOneNewline) {
    const std::string text("a\0b\xff", 4);
    std::fflush(stdout);
    joyeer_stdout_flush();
    testing::internal::CaptureStdout();
    joyeer_print_string_abi(reinterpret_cast<const uint8_t*>(text.data()), 4);
    joyeer_print_string_abi(nullptr, 0);
    std::fflush(stdout);
    joyeer_stdout_flush();
    auto captured = testing::internal::GetCapturedStdout();
    captured.erase(std::remove(captured.begin(), captured.end(), '\r'), captured.end());
    EXPECT_EQ(captured, text + "\n" + "\n");
}

TEST(RuntimeBlackBoxTest, ComparesStringsAsUnsignedBytesWithExactResults) {
    const auto compare = [](const std::string& left, const std::string& right) {
        return joyeer_string_compare_abi(
                reinterpret_cast<const uint8_t*>(left.data()), static_cast<int64_t>(left.size()),
                reinterpret_cast<const uint8_t*>(right.data()), static_cast<int64_t>(right.size()));
    };
    EXPECT_EQ(compare("", ""), 0);
    EXPECT_EQ(compare("", "a"), -1);
    EXPECT_EQ(compare("a", ""), 1);
    EXPECT_EQ(compare("abc", "abc"), 0);
    EXPECT_EQ(compare("ab", "abc"), -1);
    EXPECT_EQ(compare("abc", "ab"), 1);
    EXPECT_EQ(compare("abc", "abd"), -1);
    EXPECT_EQ(compare("b", "abc"), 1);
    EXPECT_EQ(compare(std::string("a\0b", 3), std::string("a\0c", 3)), -1);
    EXPECT_EQ(compare(std::string("a\0", 2), "a"), 1);
    EXPECT_EQ(compare("\x7f", "\x80"), -1) << "bytes above 0x7f order after ASCII";
    EXPECT_EQ(compare("\xff", "\x01"), 1);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeBlackBoxTest, ComparesStringsForEqualityByLengthAndContent) {
    const auto equal = [](const std::string& left, const std::string& right) {
        return joyeer_string_equal_abi(
                reinterpret_cast<const uint8_t*>(left.data()), static_cast<int64_t>(left.size()),
                reinterpret_cast<const uint8_t*>(right.data()), static_cast<int64_t>(right.size()));
    };
    EXPECT_TRUE(equal("", ""));
    EXPECT_TRUE(equal("same", "same"));
    EXPECT_FALSE(equal("same", "sam"));
    EXPECT_FALSE(equal("same", "samf"));
    EXPECT_TRUE(equal(std::string("a\0b", 3), std::string("a\0b", 3)));
    EXPECT_FALSE(equal(std::string("a\0b", 3), std::string("a\0c", 3)));
    EXPECT_FALSE(equal("\xff", "\x7f"));
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeBlackBoxTest, StringComparisonCoversBothEndsOfAnUnalignedShortPrefix) {
    alignas(8) std::array<uint8_t, 24> left {};
    alignas(8) std::array<uint8_t, 24> right {};
    const auto* lhs = left.data() + 1;
    const auto* rhs = right.data() + 3;
    for (int64_t count = 7; count <= 17; ++count) {
        SCOPED_TRACE(count);
        right[3 + count] = 0xff;
        EXPECT_TRUE(joyeer_string_equal_abi(lhs, count, rhs, count));
        EXPECT_EQ(joyeer_string_compare_abi(lhs, count, rhs, count), 0);
        EXPECT_EQ(joyeer_string_compare_abi(lhs, count, rhs, count + 1), -1);
        EXPECT_EQ(joyeer_string_compare_abi(rhs, count + 1, lhs, count), 1);
        right[3 + count] = 0;
        for (int64_t index = 0; index < count; ++index) {
            SCOPED_TRACE(index);
            right[3 + index] = 0xff;
            EXPECT_FALSE(joyeer_string_equal_abi(lhs, count, rhs, count));
            EXPECT_EQ(joyeer_string_compare_abi(lhs, count, rhs, count), -1);
            EXPECT_EQ(joyeer_string_compare_abi(rhs, count, lhs, count), 1);
            right[3 + index] = 0;
        }
    }

    left[1] = 0x80;
    right[3] = 0x7f;
    right[3 + 7] = 0xff;
    EXPECT_EQ(joyeer_string_compare_abi(lhs, 8, rhs, 8), 1);
    left[1] = right[3] = right[3 + 7] = 0;
    left[1 + 8] = 0x80;
    right[3 + 8] = 0x7f;
    right[3 + 9] = 0xff;
    EXPECT_EQ(joyeer_string_compare_abi(lhs, 10, rhs, 10), 1);
}

TEST(RuntimeBlackBoxTest, StringComparisonDoesNotReadPastTheShorterInput) {
#if defined(_WIN32)
    SYSTEM_INFO info {};
    GetSystemInfo(&info);
    const auto pageSize = static_cast<size_t>(info.dwPageSize);
    auto* pages = static_cast<uint8_t*>(
            VirtualAlloc(nullptr, pageSize * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    ASSERT_NE(pages, nullptr);
    DWORD oldProtection;
    const bool protectedPage = VirtualProtect(pages + pageSize, pageSize, PAGE_NOACCESS, &oldProtection) != 0;
#else
    const auto hostPageSize = sysconf(_SC_PAGESIZE);
    ASSERT_GT(hostPageSize, 0);
    const auto pageSize = static_cast<size_t>(hostPageSize);
    auto* pages = static_cast<uint8_t*>(
            mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    ASSERT_NE(pages, MAP_FAILED);
    const bool protectedPage = mprotect(pages + pageSize, pageSize, PROT_NONE) == 0;
#endif
    EXPECT_TRUE(protectedPage);
    if (protectedPage) {
        std::array<uint8_t, 24> other {};
        auto* guard = pages + pageSize;
        EXPECT_TRUE(joyeer_string_equal_abi(nullptr, 0, guard, 0));
        EXPECT_TRUE(joyeer_string_equal_abi(guard, 0, nullptr, 0));
        EXPECT_EQ(joyeer_string_compare_abi(nullptr, 0, guard, 0), 0);
        EXPECT_EQ(joyeer_string_compare_abi(guard, 0, nullptr, 0), 0);
        for (int64_t count = 7; count <= 17; ++count) {
            SCOPED_TRACE(count);
            auto* end = guard - count;
            EXPECT_TRUE(joyeer_string_equal_abi(end, count, other.data(), count));
            EXPECT_TRUE(joyeer_string_equal_abi(other.data(), count, end, count));
            EXPECT_EQ(joyeer_string_compare_abi(end, count, other.data(), count), 0);
            EXPECT_EQ(joyeer_string_compare_abi(other.data(), count, end, count), 0);
            EXPECT_EQ(joyeer_string_compare_abi(end, count, other.data(), count + 1), -1);
            EXPECT_EQ(joyeer_string_compare_abi(other.data(), count + 1, end, count), 1);
            end[count - 1] = 0xff;
            EXPECT_FALSE(joyeer_string_equal_abi(end, count, other.data(), count));
            EXPECT_FALSE(joyeer_string_equal_abi(other.data(), count, end, count));
            EXPECT_EQ(joyeer_string_compare_abi(end, count, other.data(), count), 1);
            EXPECT_EQ(joyeer_string_compare_abi(other.data(), count, end, count), -1);
            EXPECT_EQ(joyeer_string_compare_abi(end, count, other.data(), count + 1), 1);
            EXPECT_EQ(joyeer_string_compare_abi(other.data(), count + 1, end, count), -1);
            end[count - 1] = 0;
        }
    }
#if defined(_WIN32)
    EXPECT_NE(VirtualFree(pages, 0, MEM_RELEASE), 0);
#else
    EXPECT_EQ(munmap(pages, pageSize * 2), 0);
#endif
}

TEST(RuntimeBlackBoxTest, ComparisonAllocatesNothingAndConcatenationAllocatesOnce) {
    const auto baseline = joyeer_runtime_active_allocations();
    const std::string left = "left";
    const std::string right = "right";
    (void)stringsEqual(view(left), view(right));
    (void)compareStrings(view(left), view(right));
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline);

    auto joined = concatStrings(view(left), view(right));
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + 1);
    EXPECT_EQ(joined.count, 9);
    joyeer_string_destroy_abi(&joined);

    auto empty = concatStrings(view(std::string()), view(std::string()));
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + 1) << "an empty result still allocates once";
    EXPECT_EQ(empty.count, 0);
    EXPECT_NE(empty.data, nullptr);
    joyeer_string_destroy_abi(&empty);

    JoyeerString cloned {};
    joyeer_string_clone_abi(&cloned, nullptr, 0);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + 1);
    joyeer_string_destroy_abi(&cloned);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline);
}

TEST(RuntimeBlackBoxTest, ConcatenationPreservesEveryByteAndIgnoresSourceLifetime) {
    std::string left("a\0\xff", 3);
    std::string right("\x80z", 2);
    auto joined = concatStrings(view(left), view(right));
    left.assign("xxx");
    right.assign("yy");
    ASSERT_EQ(joined.count, 5);
    EXPECT_EQ(std::memcmp(joined.data, "a\0\xff\x80z", 5), 0);
    joyeer_string_destroy_abi(&joined);
    EXPECT_EQ(joined.data, nullptr);
    EXPECT_EQ(joined.count, 0);
}

TEST(RuntimeBlackBoxTest, ConcatenationPreservesUnequalBlockTailsAndUnalignedInputs) {
    alignas(8) std::array<uint8_t, 4098> left {};
    alignas(8) std::array<uint8_t, 4101> right {};
    for (size_t i = 0; i < left.size(); ++i) left[i] = static_cast<uint8_t>(i * 13 + i / 256);
    for (size_t i = 0; i < right.size(); ++i) right[i] = static_cast<uint8_t>(i * 7 + i / 256 + 1);
    for (const int64_t leftSize : {255, 256, 257, 1024, 4095, 4096, 4097}) {
        SCOPED_TRACE(leftSize);
        for (const int64_t rightSize : {0, 255, 257, 319, 1024, 1025, 4096, 4097}) {
            SCOPED_TRACE(rightSize);
            const auto baseline = joyeer_runtime_active_allocations();
            JoyeerString joined {};
            joyeer_string_concat_abi(&joined, left.data() + 1, leftSize,
                    rightSize != 0 ? right.data() + 3 : nullptr, rightSize);
            EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + 1);
            EXPECT_EQ(joined.count, leftSize + rightSize);
            EXPECT_NE(joined.data, nullptr);
            if (joined.data && joined.count == leftSize + rightSize) {
                EXPECT_EQ(std::memcmp(joined.data, left.data() + 1, leftSize), 0);
                EXPECT_EQ(std::memcmp(joined.data + leftSize, right.data() + 3, rightSize), 0);
            }
            joyeer_string_destroy_abi(&joined);
            EXPECT_EQ(joyeer_runtime_active_allocations(), baseline);
        }
    }
}

TEST(RuntimeBlackBoxTest, ConvertsByteValuesToOneByteStrings) {
    for (int value = 0; value < 256; value += 51) {
        JoyeerString text {};
        joyeer_byte_to_string_abi(&text, static_cast<uint8_t>(value));
        ASSERT_EQ(text.count, 1);
        EXPECT_EQ(text.data[0], static_cast<uint8_t>(value));
        joyeer_string_destroy_abi(&text);
    }
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeBlackBoxDeathTest, PanicPrintsTheMessageAndExitsWithFailure) {
    EXPECT_EXIT(joyeer_panic("boom"), testing::ExitedWithCode(1), "Joyeer runtime error: boom");
    EXPECT_EXIT(joyeer_panic(nullptr), testing::ExitedWithCode(1),
                "Joyeer runtime error: unknown error");
    EXPECT_EXIT(joyeer_panic(""), testing::ExitedWithCode(1), "Joyeer runtime error: \n");
}

#ifndef _WIN32
TEST(RuntimeBlackBoxDeathTest, ContractPanicExitsEvenWhenStderrHasNoReader) {
    EXPECT_EXIT({
        int ends[2];
        sigset_t signals;
        if (pipe(ends) != 0 || close(ends[0]) != 0 ||
            dup2(ends[1], STDERR_FILENO) < 0 || close(ends[1]) != 0 ||
            sigemptyset(&signals) != 0 || sigaddset(&signals, SIGPIPE) != 0 ||
            sigprocmask(SIG_UNBLOCK, &signals, nullptr) != 0 ||
            std::signal(SIGPIPE, SIG_DFL) == SIG_ERR) _exit(77);
        joyeer_panic_bytes(reinterpret_cast<const uint8_t*>("err"), 3);
    }, testing::ExitedWithCode(1), "");
}
#endif

TEST(RuntimeBlackBoxTest, StandardOutputIsOneBufferSharedByPrintAndWrite) {
    std::fflush(stdout);
    joyeer_stdout_flush();
    testing::internal::CaptureStdout();
    joyeer_print_int(1);
    const uint8_t bytes[] = {'a', 'b'};
    EXPECT_EQ(joyeer_stdout_write(bytes, 2), 0);
    joyeer_print_int(2);
    // A write larger than the buffer, then more small ones after it, keep their order.
    std::string big(20000, 'x');
    for (size_t index = 0; index < big.size(); ++index) big[index] = static_cast<char>('a' + index % 26);
    EXPECT_EQ(joyeer_stdout_write(reinterpret_cast<const uint8_t*>(big.data()), static_cast<int64_t>(big.size())), 0);
    joyeer_print_bool(true);
    for (int index = 0; index < 5000; ++index) joyeer_print_int(index);
    EXPECT_EQ(joyeer_stdout_flush(), 0);
    auto captured = testing::internal::GetCapturedStdout();
    captured.erase(std::remove(captured.begin(), captured.end(), '\r'), captured.end());
    std::string expected = "1\nab2\n" + big + "true\n";
    for (int index = 0; index < 5000; ++index) expected += std::to_string(index) + "\n";
    EXPECT_EQ(captured, expected);
    EXPECT_EQ(joyeer_stdout_flush(), 0);
}

TEST(RuntimeBlackBoxTest, StandardErrorIsWrittenAtOnceAndIndependentlyOfOutput) {
    std::fflush(stdout);
    joyeer_stdout_flush();
    testing::internal::CaptureStderr();
    joyeer_print_int(7);
    const uint8_t text[] = {'e', 'r', 'r'};
    EXPECT_EQ(joyeer_stderr_write(text, 3), 0);
    auto captured = testing::internal::GetCapturedStderr();
    EXPECT_EQ(captured, "err");
    // The output was still buffered; send it where it can be dropped.
    testing::internal::CaptureStdout();
    joyeer_stdout_flush();
    EXPECT_EQ(testing::internal::GetCapturedStdout().find('7') != std::string::npos, true);
}

TEST(RuntimeBlackBoxDeathTest, APanicWritesBufferedOutputBeforeItsMessage) {
    // The message goes to standard error; the death test's child shares its output
    // stream with the parent, so only the message and status are checked here.
    EXPECT_EXIT({
        joyeer_print_int(123);
        joyeer_panic("flushed first");
    }, testing::ExitedWithCode(1), "Joyeer runtime error: flushed first");
}

TEST(RuntimeBlackBoxTest, AllocatorCountsBlocksAndKeepsTheirContents) {
    const auto baseline = joyeer_runtime_active_allocations();
    auto* first = static_cast<uint8_t*>(joyeer_alloc(16));
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + 1);
    for (int index = 0; index < 16; ++index) first[index] = static_cast<uint8_t>(index);

    // A zero-byte request is one block with an address of its own.
    void* empty = joyeer_alloc(0);
    void* other = joyeer_alloc(0);
    ASSERT_NE(empty, nullptr);
    ASSERT_NE(other, nullptr);
    EXPECT_NE(empty, other);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + 3);

    // Growing and shrinking keep the leading bytes and do not change the count.
    first = static_cast<uint8_t*>(joyeer_realloc(first, 16, 4096));
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + 3);
    for (int index = 0; index < 16; ++index) EXPECT_EQ(first[index], index);
    first = static_cast<uint8_t*>(joyeer_realloc(first, 4096, 8));
    for (int index = 0; index < 8; ++index) EXPECT_EQ(first[index], index);

    // Reallocating nothing allocates; freeing nothing is a no-op.
    void* fresh = joyeer_realloc(nullptr, 0, 32);
    ASSERT_NE(fresh, nullptr);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + 4);
    joyeer_free(nullptr, 0);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + 4);

    joyeer_free(first, 8);
    joyeer_free(empty, 0);
    joyeer_free(other, 0);
    joyeer_free(fresh, 32);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline);
}


TEST(RuntimeBlackBoxTest, AllocatorBlocksAreAlignedAndReused) {
    const auto baseline = joyeer_runtime_active_allocations();
    // Every size class boundary and the page-rounded large sizes.
    const std::vector<size_t> sizes {1, 15, 16, 17, 255, 256, 511, 512, 513, 640, 641, 1024, 1025, 1280,
                                     4096, 32767, 32768, 32769, 65536, 100000, 1u << 20, (1u << 20) + 1};
    for (const size_t size : sizes) {
        auto* block = static_cast<uint8_t*>(joyeer_alloc(size));
        ASSERT_NE(block, nullptr) << size;
        EXPECT_EQ(reinterpret_cast<uintptr_t>(block) % 16, 0u) << size;
        block[0] = 0x5a;
        block[size - 1] = 0xa5;
        joyeer_free(block, size);
        if (size <= 32768) {
            // The freed block is the next one served for that size.
            void* again = joyeer_alloc(size);
            EXPECT_EQ(again, block) << size;
            joyeer_free(again, size);
        }
    }
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline);
}

#if defined(__linux__)
TEST(RuntimeBlackBoxTest, AllocatorGrowsWithinTheDedicatedMappingBeforeRemapping) {
    const auto baseline = joyeer_runtime_active_allocations();
    const auto hostPageSize = sysconf(_SC_PAGESIZE);
    ASSERT_GT(hostPageSize, 0);
    const auto pageSize = static_cast<uintptr_t>(hostPageSize);
    constexpr size_t initial = 32768;
    constexpr size_t promoted = 64 * 1024;
    constexpr size_t withinMapping = 1024 * 1024;
    constexpr size_t beyondMapping = 2 * withinMapping;
    auto* block = static_cast<uint8_t*>(joyeer_alloc(initial));
    std::memset(block, 0x5a, initial);
    auto* reserved = static_cast<uint8_t*>(joyeer_realloc(block, initial, promoted));
    const auto reservedAddress = reinterpret_cast<uintptr_t>(reserved);
    auto* grown = static_cast<uint8_t*>(joyeer_realloc(reserved, promoted, withinMapping));
    if (reservedAddress % pageSize != 0) {
        EXPECT_EQ(reinterpret_cast<uintptr_t>(grown), reservedAddress);
    }
    EXPECT_TRUE(std::all_of(grown, grown + initial, [](uint8_t byte) { return byte == 0x5a; }));
    grown[withinMapping - 1] = 0xa5;

    grown = static_cast<uint8_t*>(joyeer_realloc(grown, withinMapping, beyondMapping));
    EXPECT_TRUE(std::all_of(grown, grown + initial, [](uint8_t byte) { return byte == 0x5a; }));
    EXPECT_EQ(grown[withinMapping - 1], 0xa5);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + 1);
    grown[beyondMapping - 1] = 0x3c;
    const auto tail = reinterpret_cast<uintptr_t>(grown + beyondMapping - 1) & ~(pageSize - 1);
    joyeer_free(grown, beyondMapping);
    unsigned char resident;
    EXPECT_EQ(mincore(reinterpret_cast<void*>(tail), pageSize, &resident), -1);
    EXPECT_EQ(errno, ENOMEM);
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline);
}

TEST(RuntimeBlackBoxDeathTest, AllocatorCanGrowWhenOnlyTheRequestedMappingFits) {
    EXPECT_EXIT({
        constexpr size_t initial = 32768;
        constexpr size_t grown = 64 * 1024;
        auto* block = static_cast<uint8_t*>(joyeer_alloc(initial));
        block[0] = 0x5a;
        std::ifstream statm("/proc/self/statm");
        rlim_t pages = 0;
        statm >> pages;
        statm.close();
        const auto pageSize = sysconf(_SC_PAGESIZE);
        rlimit limit {};
        if (pages == 0 || pageSize <= 0 || getrlimit(RLIMIT_AS, &limit) != 0) std::exit(2);
        const auto cap = pages * static_cast<rlim_t>(pageSize) + 5 * 1024 * 1024 / 2;
        limit.rlim_cur = std::min(limit.rlim_cur, cap);
        if (setrlimit(RLIMIT_AS, &limit) != 0) std::exit(2);
        auto* direct = static_cast<uint8_t*>(joyeer_alloc(grown));
        direct[grown - 1] = 1;
        joyeer_free(direct, grown);
        block = static_cast<uint8_t*>(joyeer_realloc(block, initial, grown));
        if (block[0] != 0x5a) std::exit(3);
        block[grown - 1] = 0xa5;
        auto* other = static_cast<uint8_t*>(joyeer_alloc(1024 * 1024));
        other[0] = 0x66;
        joyeer_free(other, 1024 * 1024);
        joyeer_free(block, grown);
        std::exit(0);
    }, testing::ExitedWithCode(0), "");
}
#endif

TEST(RuntimeBlackBoxTest, AllocatorSurvivesRandomAllocationReallocationAndFree) {
    struct Block {
        uint8_t* data;
        size_t size;
        uint8_t seed;
    };
    const auto baseline = joyeer_runtime_active_allocations();
    uint64_t state = 0x9e3779b97f4a7c15ULL;
    const auto next = [&state] {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    };
    const auto pickSize = [&next] {
        switch (next() % 8) {
            case 0: return static_cast<size_t>(next() % 17);
            case 1: return static_cast<size_t>(next() % 600);
            case 2: return static_cast<size_t>(next() % 5000);
            case 3: return static_cast<size_t>(next() % 40000);
            case 4: return static_cast<size_t>(next() % 200000);
            default: return static_cast<size_t>(next() % 300);
        }
    };
    const auto fill = [](Block& block, size_t from) {
        for (size_t index = from; index < block.size; ++index) {
            block.data[index] = static_cast<uint8_t>(block.seed + index * 31);
        }
    };
    const auto check = [](const Block& block, size_t count) {
        for (size_t index = 0; index < count; ++index) {
            if (block.data[index] != static_cast<uint8_t>(block.seed + index * 31)) return false;
        }
        return true;
    };
    std::vector<Block> blocks;
    for (int step = 0; step < 20000; ++step) {
        const auto action = next() % 3;
        if (action == 0 || blocks.empty()) {
            Block block {nullptr, pickSize(), static_cast<uint8_t>(next())};
            block.data = static_cast<uint8_t*>(joyeer_alloc(block.size));
            ASSERT_NE(block.data, nullptr);
            ASSERT_EQ(reinterpret_cast<uintptr_t>(block.data) % 16, 0u);
            fill(block, 0);
            blocks.push_back(block);
        } else if (action == 1) {
            auto& block = blocks[next() % blocks.size()];
            const size_t size = pickSize();
            block.data = static_cast<uint8_t*>(joyeer_realloc(block.data, block.size, size));
            ASSERT_NE(block.data, nullptr);
            const size_t kept = std::min(block.size, size);
            ASSERT_TRUE(check(block, kept)) << "realloc " << block.size << " -> " << size;
            block.size = size;
            fill(block, 0);
        } else {
            const size_t index = next() % blocks.size();
            ASSERT_TRUE(check(blocks[index], blocks[index].size)) << "free " << blocks[index].size;
            joyeer_free(blocks[index].data, blocks[index].size);
            blocks[index] = blocks.back();
            blocks.pop_back();
        }
    }
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline + static_cast<int64_t>(blocks.size()));
    for (const auto& block : blocks) {
        ASSERT_TRUE(check(block, block.size));
        joyeer_free(block.data, block.size);
    }
    EXPECT_EQ(joyeer_runtime_active_allocations(), baseline);
}

TEST(RuntimeBlackBoxDeathTest, AllocatorReportsExhaustedAddressSpace) {
    EXPECT_EXIT(joyeer_alloc(static_cast<size_t>(1) << 62), testing::ExitedWithCode(1),
                "Joyeer runtime error: out of memory");
    EXPECT_EXIT(joyeer_alloc(static_cast<size_t>(1) << 62 | 1), testing::ExitedWithCode(1),
                "Joyeer runtime error: out of memory");
}

TEST(RuntimeBlackBoxDeathTest, AllocatorRejectsNegativeSizesAndCounterUnderflow) {
    EXPECT_EXIT(joyeer_alloc(static_cast<size_t>(-1)), testing::ExitedWithCode(1),
                "Joyeer runtime error: negative allocation size");
    EXPECT_EXIT(joyeer_realloc(nullptr, 0, static_cast<size_t>(-1)), testing::ExitedWithCode(1),
                "Joyeer runtime error: negative allocation size");
    // Freeing a block the counter never saw leaves it below zero.
    EXPECT_EXIT({
        void* block = std::malloc(8);
        joyeer_free(block, 8);
    }, testing::ExitedWithCode(1), "Joyeer runtime error: runtime allocation counter underflow");
}

TEST(RuntimeBlackBoxTest, GrowsArraysFromFourThenDoubles) {
    JoyeerArray array {};
    joyeer_array_create_owned_abi(&array, nullptr, 0, sizeof(int64_t), nullptr, nullptr);
    EXPECT_EQ(array.capacity, 0);
    const std::array<std::pair<int64_t, int64_t>, 5> steps {{
        {1, 4}, {4, 4}, {5, 8}, {9, 16}, {17, 32},
    }};
    int64_t appended = 0;
    for (const auto& [count, capacity] : steps) {
        while (appended < count) {
            joyeer_array_append_owned_abi(&array, &appended);
            ++appended;
        }
        EXPECT_EQ(array.count, count);
        EXPECT_EQ(array.capacity, capacity) << "after " << count << " elements";
    }
    joyeer_array_destroy_abi(&array);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeBlackBoxDeathTest, CollectionSizeOverflowTrapsBeforeAllocatingOrScanning) {
    const auto maximum = std::numeric_limits<int64_t>::max();
    JoyeerArray array {};
    EXPECT_EXIT(joyeer_array_create_owned_abi(&array, nullptr, maximum, 8, nullptr, nullptr),
                testing::ExitedWithCode(1), "integer multiplication overflow");
    const IntEntry first { 17, 42 };
    auto dictionary = createDictionary(
            &first, 1, sizeof(int64_t), sizeof(int64_t),
            sizeof(IntEntry), offsetof(IntEntry, value), JOYEER_DICTIONARY_KEY_INT);
    EXPECT_EXIT(
            static_cast<void>(joyeer_dictionary_find_abi(
                    dictionary.data, maximum, &first.key, sizeof(first.key), JOYEER_DICTIONARY_KEY_INT)),
            testing::ExitedWithCode(1), "integer multiplication overflow");
    EXPECT_EXIT(
            static_cast<void>(joyeer_dictionary_find_abi(
                    dictionary.data, maximum / static_cast<int64_t>(sizeof(IntEntry)) + 1,
                    &first.key, sizeof(first.key), JOYEER_DICTIONARY_KEY_INT)),
            testing::ExitedWithCode(1), "integer addition overflow");
    joyeer_dictionary_destroy_abi(&dictionary);
}

TEST(RuntimeBlackBoxDeathTest, ArrayAppendChecksTheWriteOffsetBeforeCopying) {
    const int64_t value = 7;
    auto array = createArray(&value, 1, sizeof(value));
    EXPECT_EXIT({
        array.count = int64_t{1} << 60;
        array.capacity = array.count + 1;
        joyeer_array_append_owned_abi(&array, &value);
    }, testing::ExitedWithCode(1), "integer multiplication overflow");
    EXPECT_EXIT({
        array.count = std::numeric_limits<int64_t>::max() / 8;
        array.capacity = array.count + 1;
        joyeer_array_append_owned_abi(&array, &value);
    }, testing::ExitedWithCode(1), "integer addition overflow");
    joyeer_array_destroy_abi(&array);
}

TEST(RuntimeBlackBoxDeathTest, ArrayDestroyChecksTheLastAddressBeforeDispatch) {
    EXPECT_EXIT({
        int64_t value = 7;
        JoyeerArray array {};
        joyeer_array_create_owned_abi(&array, &value, 1, sizeof(value), nullptr,
            [](void*) { std::exit(42); });
        array.count = std::numeric_limits<int64_t>::max() / 8 + 1;
        joyeer_array_destroy_abi(&array);
    }, testing::ExitedWithCode(1), "integer addition overflow");
}

TEST(RuntimeBlackBoxTest, ArrayCallbacksKeepTheirOrderAndZeroStrideBehavior) {
    static std::vector<int64_t> calls;
    calls.clear();
    const auto clone = [](void* to, const void* from) {
        int64_t value;
        std::memcpy(&value, from, sizeof(value));
        calls.push_back(value);
        std::memcpy(to, from, sizeof(value));
    };
    const auto destroy = [](void* element) {
        int64_t value;
        std::memcpy(&value, element, sizeof(value));
        calls.push_back(-value);
    };
    const std::array<int64_t, 4> values {1, 2, 3, 4};
    JoyeerArray source {};
    JoyeerArray copy {};
    joyeer_array_create_owned_abi(&source, values.data(), values.size(), sizeof(values[0]), clone, destroy);
    joyeer_array_clone_abi(&copy, source.data, source.count);
    joyeer_array_destroy_abi(&copy);
    joyeer_array_destroy_abi(&source);
    EXPECT_EQ(calls, (std::vector<int64_t>{1, 2, 3, 4, -4, -3, -2, -1, -4, -3, -2, -1}));

    static std::vector<uintptr_t> zeroStrideAddresses;
    zeroStrideAddresses.clear();
    joyeer_array_create_owned_abi(&source, nullptr, 3, 0,
            [](void*, const void*) { ADD_FAILURE() << "zero-stride clone called its callback"; },
            [](void* element) { zeroStrideAddresses.push_back(reinterpret_cast<uintptr_t>(element)); });
    joyeer_array_clone_abi(&copy, source.data, source.count);
    const auto sourceData = reinterpret_cast<uintptr_t>(source.data);
    const auto copyData = reinterpret_cast<uintptr_t>(copy.data);
    ASSERT_NE(sourceData, copyData);
    joyeer_array_destroy_abi(&copy);
    joyeer_array_destroy_abi(&source);
    EXPECT_EQ(zeroStrideAddresses,
            (std::vector<uintptr_t>{copyData, copyData, copyData, sourceData, sourceData, sourceData}));
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

TEST(RuntimeBlackBoxTest, AppendsUnalignedEightByteElementsAcrossGrowth) {
    JoyeerArray array {};
    joyeer_array_create_owned_abi(&array, nullptr, 0, 8, nullptr, nullptr);
    alignas(8) std::array<uint8_t, 9> input {};
    const auto* unaligned = input.data() + 1;
    for (uint8_t first = 0; first < 17; ++first) {
        input[1] = first;
        input[8] = 255 - first;
        joyeer_array_append_owned_abi(&array, unaligned);
    }
    ASSERT_EQ(array.count, 17);
    const auto* bytes = static_cast<const uint8_t*>(array.data);
    for (int index = 0; index < 17; ++index) {
        EXPECT_EQ(bytes[index * 8], index);
        EXPECT_EQ(bytes[index * 8 + 7], 255 - index);
    }
    joyeer_array_destroy_abi(&array);
}

TEST(RuntimeBlackBoxTest, ClonesAnEmptyArrayAndKeepsItIndependent) {
    JoyeerArray source {};
    joyeer_array_create_owned_abi(&source, nullptr, 0, sizeof(int64_t), nullptr, nullptr);
    JoyeerArray copy {};
    joyeer_array_clone_abi(&copy, source.data, source.count);
    const int64_t value = 7;
    joyeer_array_append_owned_abi(&copy, &value);
    EXPECT_EQ(source.count, 0);
    EXPECT_EQ(copy.count, 1);
    joyeer_array_destroy_abi(&copy);
    joyeer_array_destroy_abi(&source);
    EXPECT_EQ(joyeer_runtime_active_allocations(), 0);
}

} // namespace
