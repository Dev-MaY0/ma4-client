#pragma once
#include <string>
#include <cstdint>
#include "util/Crypto.h"

namespace SDK {
    class StringHash {
    public:
        std::string string;
        int64_t hash;

    private:
    public:
        StringHash(int64_t hash, std::string text)
            : hash(hash)
            , string(text.c_str()) {};

        bool operator==(int64_t right) { return right == hash; }

        bool operator==(std::string const& right) { return string == right; }

        bool operator!=(int64_t right) { return !operator==(right); }

        bool operator!=(std::string const& right) { return !operator==(right); }

        std::string getString() { return string; }
    };

    class HashedString {
    public:
        int64_t hash;

    private:
        std::string string;

    private:
        HashedString* lastCompare;
        // 1.26.70: the game's HashedString is 0x38 bytes (string variant index at +0x28, last match at +0x30) and its string
        // compare writes the last match back into the key. Without this spare qword a HashedString on the stack was
        // overrun by 8 bytes (the /GS cookie failed in MaterialPtr::getUIColor and killed the game).
        uintptr_t lastMatchGen70 = 0;

    public:
        HashedString(int64_t hash, std::string text)
            : hash(hash)
            , string(text.c_str())
            , lastCompare(nullptr) {};

        std::string getString() { return string; }

        HashedString(std::string const& str)
            : string(str.c_str())
            , lastCompare(nullptr) {
            hash = util::fnv1a_64(str);
            string = str;
        }

        HashedString(HashedString const& that) {
            this->string = that.string;
            this->hash = that.hash;
            this->lastCompare = nullptr;
        }

        HashedString& operator=(HashedString const& right) {
            this->string = right.string;
            this->hash = right.hash;
            this->lastCompare = nullptr;
            return *this;
        }

        HashedString() = default;

        bool operator==(uint64_t right) { return right == hash; }

        bool operator==(std::string const& right) { return string == right; }

        bool operator!=(uint64_t right) { return !operator==(right); }

        bool operator!=(std::string const& right) { return !operator==(right); }
    };
}
