#pragma once
// A small strict JSON reader and writer for the files of the server part. Worker thread only.
// Objects keep the order of their members and numbers their text, so a file that is read and written
// back keeps what this version does not know.

#include <string>
#include <string_view>
#include <vector>

namespace LootServer::Json
{
    enum Type { kNull, kBool, kNumber, kString, kArray, kObject };

    struct Member;

    struct Value
    {
        Type type = kNull;
        bool flag = false;
        std::string text;            // kString: UTF-8. kNumber: as in the file
        std::vector<Value> items;    // kArray
        std::vector<Member> members; // kObject

        const Value* Find(std::string_view name) const; // nullptr also if this is no object
        Value* Find(std::string_view name) { return const_cast<Value*>(static_cast<const Value*>(this)->Find(name)); }
        Value& Set(std::string_view name, Value value); // replaces or appends
        double Number() const;
    };

    struct Member
    {
        std::string name;
        Value value;
    };

    Value Text(std::string_view text);
    Value Number(long long number);
    Value Bool(bool flag);

    // RFC 8259, UTF-8, a byte order mark is allowed. Refused: comments, trailing commas, a name twice in
    // one object, more than 32 levels. error: "line 3: ..."
    bool Parse(std::string_view text, Value& out, std::string& error);
    std::string Write(const Value& value); // indented, line feeds
}
