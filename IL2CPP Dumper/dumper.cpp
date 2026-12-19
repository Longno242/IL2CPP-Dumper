#define _CRT_SECURE_NO_WARNINGS
#include "dumper.h"
#include "../shared/dump_util.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

    constexpr size_t kRuntimeMethodBodyMax = 128;

    // SEH-safe copy: no C++ objects inside __try (MSVC requirement).
    bool SafeCopyBytes(const void* address, void* dest, size_t size) {
        if (!address || !dest || size == 0) return false;
        __try {
            std::memcpy(dest, address, size);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    std::string CaptureMethodBodyHex(void* code, uint32_t& sizeOut) {
        sizeOut = 0;
        if (!code) return {};
        uint8_t buf[kRuntimeMethodBodyMax];
        if (!SafeCopyBytes(code, buf, sizeof(buf))) return {};
        size_t int3Run = 0;
        size_t cut = sizeof(buf);
        for (size_t i = 0; i < sizeof(buf); ++i) {
            if (buf[i] == 0xCC) {
                if (++int3Run >= 4) {
                    cut = i + 1 - int3Run;
                    break;
                }
            } else {
                int3Run = 0;
            }
        }
        if (cut == 0) cut = 16;
        static const char* kHex = "0123456789ABCDEF";
        std::string hex;
        hex.reserve(cut * 2);
        for (size_t i = 0; i < cut; ++i) {
            hex.push_back(kHex[(buf[i] >> 4) & 0xF]);
            hex.push_back(kHex[buf[i] & 0xF]);
        }
        sizeOut = static_cast<uint32_t>(cut);
        return hex;
    }


    std::string CurrentTimestamp() {
        auto now = std::chrono::system_clock::now();
        auto t   = std::chrono::system_clock::to_time_t(now);
        std::tm tm{};
        localtime_s(&tm, &t);
        std::ostringstream os;
        os << std::put_time(&tm, "%Y-%m-%d %H:%M:%S");
        return os.str();
    }

    std::string SanitizeFileName(const std::string& in) {
        std::string out;
        out.reserve(in.size());
        for (unsigned char c : in) {
            if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"' ||
                c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') {
                out += '_';
            } else {
                out += static_cast<char>(c);
            }
        }
        while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
        if (out.empty()) out = "image";
        return out;
    }

    // Prefer the real assembly name for images/ output (Assembly-CSharp.dll -> Assembly-CSharp.cs).
    std::string ImageDumpFileName(const std::string& image_name) {
        std::string name = SanitizeFileName(image_name);
        auto ends_with_ci = [](const std::string& s, const char* ext) {
            const size_t n = std::strlen(ext);
            if (s.size() < n) return false;
            for (size_t i = 0; i < n; ++i) {
                const char a = s[s.size() - n + i];
                const char b = ext[i];
                const char al = (a >= 'A' && a <= 'Z') ? static_cast<char>(a - 'A' + 'a') : a;
                const char bl = (b >= 'A' && b <= 'Z') ? static_cast<char>(b - 'A' + 'a') : b;
                if (al != bl) return false;
            }
            return true;
        };
        if (ends_with_ci(name, ".dll") || ends_with_ci(name, ".exe") || ends_with_ci(name, ".hpp") || ends_with_ci(name, ".cs")) {
            name = name.substr(0, name.find_last_of('.'));
        }
        return name + ".cs";
    }

    bool IsKeyword(const std::string& s) {
        static const std::unordered_set<std::string> kws = {
            "alignas","alignof","and","and_eq","asm","auto","bitand","bitor","bool","break","case",
            "catch","char","class","compl","concept","const","consteval","constexpr","constinit",
            "continue","co_await","co_return","co_yield","decltype","default","delete","do","double",
            "dynamic_cast","else","enum","explicit","export","extern","false","float","for","friend",
            "goto","if","inline","int","long","mutable","namespace","new","noexcept","not","not_eq",
            "nullptr","operator","or","or_eq","private","protected","public","register","reinterpret_cast",
            "requires","return","short","signed","sizeof","static","static_assert","static_cast","struct",
            "switch","template","this","thread_local","throw","true","try","typedef","typeid","typename",
            "union","unsigned","using","virtual","void","volatile","wchar_t","while","xor","xor_eq",
            "event","params","base","object","string","decimal","checked","unchecked","lock","nameof",
            "record","var","when","with","yield","async","await","fn","let","mut","mod","crate","self",
            "super","type","where","use","pub","ref","match","loop","move","dyn","impl","trait","as",
            "in","is","from","import","pass","None","True","False","lambda","nonlocal","global","def"
        };
        return kws.count(s) > 0;
    }

    std::string SanitizeIdent(const std::string& in) {
        if (in.empty()) return "_";

        std::string out;
        out.reserve(in.size());
        for (char c : in) {
            if ((c >= 'a' && c <= 'z') ||
                (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') ||
                c == '_') {
                out += c;
            } else {
                out += '_';
            }
        }
        if (out[0] >= '0' && out[0] <= '9') {
            out.insert(out.begin(), '_');
        }
        if (IsKeyword(out)) out += '_';
        return out;
    }

    std::string ToSnakeCase(const std::string& in) {
        std::string out;
        out.reserve(in.size());
        for (char c : in) {
            if (c >= 'A' && c <= 'Z') {
                if (!out.empty()) out += '_';
                out += (char)(c - 'A' + 'a');
            } else if (c >= 'a' && c <= 'z') {
                out += c;
            } else if (c >= '0' && c <= '9') {
                out += c;
            } else if (c == '_') {
                if (!out.empty() && out.back() != '_') out += '_';
            }
        }
        if (out.empty()) return "_";
        if (out[0] >= '0' && out[0] <= '9') {
            out.insert(out.begin(), '_');
        }
        if (IsKeyword(out)) out += '_';
        return out;
    }

    std::string Hex(uint64_t v) {
        std::ostringstream os;
        os << "0x" << std::uppercase << std::hex << v;
        return os.str();
    }

    std::string HexJson(uint64_t v) {
        std::ostringstream os;
        os << "\"0x" << std::uppercase << std::hex << v << "\"";
        return os.str();
    }

    std::string Indent(int level) {
        return std::string((size_t)level * 4, ' ');
    }

    std::string JsonEscape(const std::string& s) {
        std::ostringstream os;
        for (unsigned char c : s) {
            switch (c) {
                case '"':  os << "\\\""; break;
                case '\\': os << "\\\\"; break;
                case '\b': os << "\\b"; break;
                case '\f': os << "\\f"; break;
                case '\n': os << "\\n"; break;
                case '\r': os << "\\r"; break;
                case '\t': os << "\\t"; break;
                default:
                    if (c < 0x20) {
                        os << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                           << static_cast<int>(c) << std::dec << std::setfill(' ');
                    } else {
                        os << static_cast<char>(c);
                    }
                    break;
            }
        }
        return os.str();
    }

    std::string PrettyType(const std::string& t) {
        if (t == "System.Void")    return "void";
        if (t == "System.Boolean") return "bool";
        if (t == "System.Byte")    return "byte";
        if (t == "System.SByte")   return "sbyte";
        if (t == "System.Char")    return "char";
        if (t == "System.Int16")   return "short";
        if (t == "System.UInt16")  return "ushort";
        if (t == "System.Int32")   return "int";
        if (t == "System.UInt32")  return "uint";
        if (t == "System.Int64")   return "long";
        if (t == "System.UInt64")  return "ulong";
        if (t == "System.Single")  return "float";
        if (t == "System.Double")  return "double";
        if (t == "System.Decimal") return "decimal";
        if (t == "System.String")  return "string";
        if (t == "System.Object")  return "object";
        return t;
    }

    std::string AccessLevel(uint32_t flags) {
        switch (flags & RRID_METHOD_ACCESS_LEVEL_MASK) {
            case RRID_METHOD_ACCESS_LEVEL_PRIVATE:             return "private";
            case RRID_METHOD_ACCESS_LEVEL_PRIVATE_PROTECTED:   return "private protected";
            case RRID_METHOD_ACCESS_LEVEL_INTERNAL:            return "internal";
            case RRID_METHOD_ACCESS_LEVEL_PROTECTED:           return "protected";
            case RRID_METHOD_ACCESS_LEVEL_PROTECTED_INTERNAL:  return "protected internal";
            case RRID_METHOD_ACCESS_LEVEL_PUBLIC:              return "public";
            default:                                           return "private";
        }
    }

    std::string FieldModifiers(uint32_t flags) {
        std::string m;
        if (flags & RRID_FIELD_ATTRIBUTE_STATIC)   m += "static ";
        if (flags & RRID_FIELD_ATTRIBUTE_CONST)    m += "const ";
        if (flags & RRID_FIELD_ATTRIBUTE_READONLY) m += "readonly ";
        return m;
    }

    std::string MethodModifiers(uint32_t flags) {
        std::string m;
        if (flags & RRID_METHOD_ATTRIBUTE_STATIC)       m += "static ";
        if (flags & RRID_METHOD_ATTRIBUTE_ABSTRACT)     m += "abstract ";
        if (flags & RRID_METHOD_ATTRIBUTE_VIRTUAL)      m += "virtual ";
        if (flags & RRID_METHOD_ATTRIBUTE_FINAL)        m += "sealed ";
        if (flags & RRID_METHOD_ATTRIBUTE_NEW_SLOT)     m += "new ";
        if (flags & RRID_METHOD_ATTRIBUTE_PINVOKE_IMPL) m += "extern ";
        return m;
    }

    std::string BuildSignature(RridMethod* m) {
        std::ostringstream os;
        os << AccessLevel(m->get_flags()) << ' '
           << MethodModifiers(m->get_flags())
           << PrettyType(m->get_return_type()) << ' '
           << m->get_name() << '(';

        const auto& params = m->get_params();
        for (size_t i = 0; i < params.size(); ++i) {
            if (i) os << ", ";
            os << PrettyType(params[i].first) << ' ' << params[i].second;
        }
        os << ')';
        return os.str();
    }

    std::string BuildFieldSignature(RridField* f) {
        std::ostringstream os;
        os << AccessLevel(f->get_flags()) << ' '
           << FieldModifiers(f->get_flags())
           << PrettyType(f->get_type()) << ' '
           << f->get_name();
        return os.str();
    }

    std::string UniqueName(std::unordered_set<std::string>& used, std::string base) {
        if (base.empty()) base = "_";
        std::string candidate = base;
        int n = 2;
        while (used.count(candidate)) {
            candidate = base + "_" + std::to_string(n++);
        }
        used.insert(candidate);
        return candidate;
    }

    std::string ClassIdent(RridClass* cls) {
        const std::string ns = cls->get_namespace();
        const std::string cname = cls->get_name();
        return SanitizeIdent(ns.empty() ? cname : (ns + "_" + cname));
    }

    std::string ClassFullName(RridClass* cls) {
        const std::string ns = cls->get_namespace();
        const std::string cname = cls->get_name();
        return ns.empty() ? cname : (ns + "." + cname);
    }

    std::string MethodIdentBase(RridMethod* m) {
        std::string base = SanitizeIdent(m->get_name());
        if (m->get_param_count() == 0) {
            base += "_0";
        }
        for (const auto& param : m->get_params()) {
            base += "_" + SanitizeIdent(PrettyType(param.first));
        }
        return base + "_RVA";
    }

    std::string ClassKindLine(RridClass* cls) {
        const std::string parent = cls->get_parent_full_name();
        const auto& ifaces = cls->get_interface_full_names();

        std::ostringstream os;
        os << (cls->is_enum() ? "enum" : (cls->is_valuetype() ? "struct" : "class"))
           << " " << ClassFullName(cls)
           << "  (ClassRVA " << Hex(cls->get_class_rva()) << ")";
        if (!parent.empty()) {
            os << "  extends " << parent;
        }
        if (!ifaces.empty()) {
            os << "  implements ";
            for (size_t i = 0; i < ifaces.size(); ++i) {
                if (i) os << ", ";
                os << ifaces[i];
            }
        }
        if (cls->is_generic()) {
            os << "  [generic]";
        }
        return os.str();
    }

    struct IndexEntry {
        std::string kind;
        std::string fullName;
        std::string symbol;
        std::string image;
        std::string signature;
        uint64_t rva = 0;
        uint64_t offset = 0;
        uint64_t methodInfoRva = 0;
    };

    struct IndexCollector {
        std::vector<IndexEntry> entries;

        void add_method(const std::string& image, const std::string& classFullName,
                        const std::string& classPath, RridMethod* m, const std::string& symbol) {
            IndexEntry e;
            e.kind = "method";
            e.fullName = classFullName + "." + m->get_name();
            e.symbol = classPath + "::" + symbol;
            e.image = image;
            e.signature = BuildSignature(m);
            e.rva = m->get_method_rva();
            e.methodInfoRva = m->get_method_info_rva();
            entries.push_back(std::move(e));
        }

        void add_field(const std::string& image, const std::string& classFullName,
                       const std::string& classPath, RridField* f, const std::string& symbol, bool isStatic) {
            IndexEntry e;
            e.kind = isStatic ? "staticField" : "instanceField";
            e.fullName = classFullName + "." + f->get_name();
            e.symbol = classPath + "::" + symbol;
            e.image = image;
            e.signature = BuildFieldSignature(f);
            if (isStatic) {
                e.offset = f->get_static_rva();
            } else {
                e.offset = f->get_offset();
            }
            entries.push_back(std::move(e));
        }

        void add_class(const std::string& image, const std::string& classFullName,
                       const std::string& classPath, RridClass* cls) {
            IndexEntry e;
            e.kind = "class";
            e.fullName = classFullName;
            e.symbol = classPath + "::ClassRVA";
            e.image = image;
            e.rva = cls->get_class_rva();
            entries.push_back(std::move(e));
        }
    };

    // ---- C++ ----

    void WriteClassCpp(std::ostream& out, RridClass* cls, int indent,
                       const std::string& imageName, const std::string& classPath,
                       IndexCollector* index) {
        const std::string pad   = Indent(indent);
        const std::string inner = Indent(indent + 1);
        const bool is_enum      = cls->is_enum();
        const std::string full  = ClassFullName(cls);
        const std::string path  = classPath.empty() ? ClassIdent(cls) : (classPath + "::" + ClassIdent(cls));

        if (index) {
            index->add_class(imageName, full, path, cls);
        }

        out << pad << "// " << ClassKindLine(cls) << "\n";
        out << pad << "namespace " << ClassIdent(cls) << " {\n";
        out << inner << "constexpr uint64_t ClassRVA = " << Hex(cls->get_class_rva()) << ";\n";

        auto fields = cls->get_fields();
        if (!fields.empty()) {
            if (is_enum) {
                out << "\n" << inner << "// enum values\n";
                std::unordered_set<std::string> used{"ClassRVA"};
                for (auto* f : fields) {
                    const std::string ident = UniqueName(used, SanitizeIdent(f->get_name()));
                    out << inner << "constexpr int64_t " << ident
                        << " = " << f->get_offset() << "; // " << BuildFieldSignature(f) << "\n";
                }
            } else {
                out << "\n" << inner << "// fields\n";
                std::unordered_set<std::string> used{"ClassRVA"};
                for (auto* f : fields) {
                    const bool        is_static = f->is_static();
                    const std::string suffix    = is_static ? "_StaticOffset" : "_Offset";
                    const std::string ident     = UniqueName(used, SanitizeIdent(f->get_name()) + suffix);
                    const uint64_t    value     = is_static ? f->get_static_rva() : f->get_offset();
                    out << inner << "constexpr uint64_t " << ident
                        << " = " << Hex(value) << "; // " << BuildFieldSignature(f) << "\n";
                    if (index) {
                        index->add_field(imageName, full, path, f, ident, is_static);
                    }
                }
            }
        }

        auto methods = cls->get_methods();
        if (!methods.empty()) {
            out << "\n" << inner << "// methods\n";
            std::unordered_set<std::string> used{"ClassRVA"};
            for (auto* m : methods) {
                const std::string ident = UniqueName(used, MethodIdentBase(m));
                out << inner << "constexpr uint64_t " << ident
                    << " = " << Hex(m->get_method_rva()) << "; // " << BuildSignature(m) << "\n";
                if (m->get_method_info_rva()) {
                    out << inner << "constexpr uint64_t " << ident << "_MethodInfo"
                        << " = " << Hex(m->get_method_info_rva()) << "; // MethodInfo for " << m->get_name() << "\n";
                }
                if (index) {
                    index->add_method(imageName, full, path, m, ident);
                }
            }
        }

        auto nested = cls->get_nested_types();
        if (!nested.empty()) {
            out << "\n" << inner << "// nested types\n";
            for (auto* nested_cls : nested) {
                out << "\n";
                WriteClassCpp(out, nested_cls, indent + 1, imageName, path, index);
            }
        }

        out << pad << "}\n\n";
    }

    void WriteImageCpp(std::ostream& out, RridImage* img, int indent, IndexCollector* index) {
        const std::string pad = Indent(indent);
        out << pad << "// ==== image: " << img->get_name()
            << "   ModuleBase " << Hex(img->get_module_base())
            << "   ImageRVA " << Hex(img->get_image_rva()) << "\n";
        const std::string img_ident = SanitizeIdent(img->get_name());
        out << pad << "namespace " << img_ident << " {\n\n";
        out << pad << "    constexpr uint64_t ModuleBase = " << Hex(img->get_module_base()) << ";\n";
        out << pad << "    constexpr uint64_t ImageRVA   = " << Hex(img->get_image_rva())   << ";\n\n";
        for (auto* cls : img->get_classes()) {
            WriteClassCpp(out, cls, indent + 1, img->get_name(), SanitizeIdent(img->get_name()), index);
        }
        out << pad << "} // " << img_ident << "\n\n";
    }

    // ---- C# ----

    void WriteClassCSharp(std::ostream& out, RridClass* cls, int indent) {
        const std::string pad   = Indent(indent);
        const std::string inner = Indent(indent + 1);
        const bool is_enum      = cls->is_enum();

        out << pad << "// " << ClassKindLine(cls) << "\n";
        out << pad << "public static class " << ClassIdent(cls) << "\n" << pad << "{\n";
        out << inner << "public const ulong ClassRVA = " << Hex(cls->get_class_rva()) << ";\n";

        auto fields = cls->get_fields();
        if (!fields.empty()) {
            if (is_enum) {
                out << "\n" << inner << "// enum values\n";
                std::unordered_set<std::string> used{"ClassRVA"};
                for (auto* f : fields) {
                    const std::string ident = UniqueName(used, SanitizeIdent(f->get_name()));
                    out << inner << "public const long " << ident
                        << " = " << f->get_offset() << "; // " << BuildFieldSignature(f) << "\n";
                }
            } else {
                out << "\n" << inner << "// fields\n";
                std::unordered_set<std::string> used{"ClassRVA"};
                for (auto* f : fields) {
                    const bool        is_static = f->is_static();
                    const std::string suffix    = is_static ? "_StaticOffset" : "_Offset";
                    const std::string ident     = UniqueName(used, SanitizeIdent(f->get_name()) + suffix);
                    const uint64_t    value     = is_static ? f->get_static_rva() : f->get_offset();
                    out << inner << "public const ulong " << ident
                        << " = " << Hex(value) << "; // " << BuildFieldSignature(f) << "\n";
                }
            }
        }

        auto methods = cls->get_methods();
        if (!methods.empty()) {
            out << "\n" << inner << "// methods\n";
            std::unordered_set<std::string> used{"ClassRVA"};
            for (auto* m : methods) {
                const std::string ident = UniqueName(used, MethodIdentBase(m));
                out << inner << "public const ulong " << ident
                    << " = " << Hex(m->get_method_rva()) << "; // " << BuildSignature(m) << "\n";
                if (m->get_method_info_rva()) {
                    out << inner << "public const ulong " << ident << "_MethodInfo"
                        << " = " << Hex(m->get_method_info_rva()) << ";\n";
                }
            }
        }

        auto nested = cls->get_nested_types();
        if (!nested.empty()) {
            out << "\n" << inner << "// nested types\n";
            for (auto* nested_cls : nested) {
                out << "\n";
                WriteClassCSharp(out, nested_cls, indent + 1);
            }
        }

        out << pad << "}\n\n";
    }

    void WriteImageCSharp(std::ostream& out, RridImage* img, int indent = 0) {
        const std::string pad = Indent(indent);
        out << pad << "// ==== image: " << img->get_name()
            << "   ModuleBase " << Hex(img->get_module_base())
            << "   ImageRVA " << Hex(img->get_image_rva()) << "\n";
        const std::string img_ident = SanitizeIdent(img->get_name());
        out << pad << "public static class " << img_ident << "\n" << pad << "{\n";
        out << pad << "    public const ulong ModuleBase = " << Hex(img->get_module_base()) << ";\n";
        out << pad << "    public const ulong ImageRVA   = " << Hex(img->get_image_rva())   << ";\n\n";
        for (auto* cls : img->get_classes()) {
            WriteClassCSharp(out, cls, indent + 1);
        }
        out << pad << "}\n\n";
    }

    // ---- Rust ----

    void WriteClassRust(std::ostream& out, RridClass* cls, int indent) {
        const std::string pad   = Indent(indent);
        const std::string inner = Indent(indent + 1);
        const bool is_enum      = cls->is_enum();
        const std::string ident = ToSnakeCase(ClassIdent(cls));

        out << pad << "// " << (is_enum ? "enum" : "class") << " " << ClassFullName(cls)
            << "  (ClassRVA " << Hex(cls->get_class_rva()) << ")\n";
        out << pad << "pub mod " << ident << " {\n";
        out << inner << "pub const CLASS_RVA: u64 = " << Hex(cls->get_class_rva()) << ";\n";

        auto fields = cls->get_fields();
        if (!fields.empty()) {
            if (is_enum) {
                out << "\n" << inner << "// enum values\n";
                std::unordered_set<std::string> used{"CLASS_RVA"};
                for (auto* f : fields) {
                    const std::string name = UniqueName(used, ToSnakeCase(SanitizeIdent(f->get_name())));
                    out << inner << "pub const " << name << ": i64 = "
                        << f->get_offset() << "; // " << BuildFieldSignature(f) << "\n";
                }
            } else {
                out << "\n" << inner << "// fields\n";
                std::unordered_set<std::string> used{"CLASS_RVA"};
                for (auto* f : fields) {
                    const bool        is_static = f->is_static();
                    const std::string suffix    = is_static ? "_static_offset" : "_offset";
                    const std::string name      = UniqueName(used, ToSnakeCase(SanitizeIdent(f->get_name())) + suffix);
                    const uint64_t    value     = is_static ? f->get_static_rva() : f->get_offset();
                    out << inner << "pub const " << name << ": u64 = "
                        << Hex(value) << "; // " << BuildFieldSignature(f) << "\n";
                }
            }
        }

        auto methods = cls->get_methods();
        if (!methods.empty()) {
            out << "\n" << inner << "// methods\n";
            std::unordered_set<std::string> used{"CLASS_RVA"};
            for (auto* m : methods) {
                const std::string name = UniqueName(used, ToSnakeCase(MethodIdentBase(m)));
                out << inner << "pub const " << name << ": u64 = "
                    << Hex(m->get_method_rva()) << "; // " << BuildSignature(m) << "\n";
            }
        }

        auto nested = cls->get_nested_types();
        if (!nested.empty()) {
            out << "\n" << inner << "// nested types\n";
            for (auto* nested_cls : nested) {
                out << "\n";
                WriteClassRust(out, nested_cls, indent + 1);
            }
        }

        out << pad << "}\n\n";
    }

    void WriteImageRust(std::ostream& out, RridImage* img, int indent = 0) {
        const std::string pad = Indent(indent);
        const std::string img_ident = ToSnakeCase(SanitizeIdent(img->get_name()));
        out << pad << "// ==== image: " << img->get_name()
            << "   ModuleBase " << Hex(img->get_module_base())
            << "   ImageRVA " << Hex(img->get_image_rva()) << "\n";
        out << pad << "pub mod " << img_ident << " {\n";
        out << pad << "    pub const MODULE_BASE: u64 = " << Hex(img->get_module_base()) << ";\n";
        out << pad << "    pub const IMAGE_RVA: u64   = " << Hex(img->get_image_rva())   << ";\n\n";
        for (auto* cls : img->get_classes()) {
            WriteClassRust(out, cls, indent + 1);
        }
        out << pad << "}\n\n";
    }

    // ---- Python ----

    void WriteClassPython(std::ostream& out, RridClass* cls, int indent) {
        const std::string pad   = Indent(indent);
        const std::string inner = Indent(indent + 1);
        const bool is_enum      = cls->is_enum();

        out << pad << "# " << (is_enum ? "enum" : "class") << " " << ClassFullName(cls)
            << "  (ClassRVA " << Hex(cls->get_class_rva()) << ")\n";
        out << pad << "class " << ClassIdent(cls) << ":\n";
        out << inner << "CLASS_RVA = " << Hex(cls->get_class_rva()) << "\n";

        auto fields = cls->get_fields();
        if (!fields.empty()) {
            if (is_enum) {
                out << "\n" << inner << "# enum values\n";
                std::unordered_set<std::string> used{"CLASS_RVA"};
                for (auto* f : fields) {
                    const std::string ident = UniqueName(used, SanitizeIdent(f->get_name()));
                    out << inner << ident << " = " << f->get_offset()
                        << "  # " << BuildFieldSignature(f) << "\n";
                }
            } else {
                out << "\n" << inner << "# fields\n";
                std::unordered_set<std::string> used{"CLASS_RVA"};
                for (auto* f : fields) {
                    const bool        is_static = f->is_static();
                    const std::string suffix    = is_static ? "_StaticOffset" : "_Offset";
                    const std::string ident     = UniqueName(used, SanitizeIdent(f->get_name()) + suffix);
                    const uint64_t    value     = is_static ? f->get_static_rva() : f->get_offset();
                    out << inner << ident << " = " << Hex(value)
                        << "  # " << BuildFieldSignature(f) << "\n";
                }
            }
        }

        auto methods = cls->get_methods();
        if (!methods.empty()) {
            out << "\n" << inner << "# methods\n";
            std::unordered_set<std::string> used{"CLASS_RVA"};
            for (auto* m : methods) {
                const std::string ident = UniqueName(used, MethodIdentBase(m));
                out << inner << ident << " = " << Hex(m->get_method_rva())
                    << "  # " << BuildSignature(m) << "\n";
            }
        }

        auto nested = cls->get_nested_types();
        if (!nested.empty()) {
            out << "\n" << inner << "# nested types\n";
            for (auto* nested_cls : nested) {
                out << "\n";
                WriteClassPython(out, nested_cls, indent + 1);
            }
        }

        out << "\n";
    }

    void WriteImagePython(std::ostream& out, RridImage* img, int indent = 0) {
        const std::string pad = Indent(indent);
        const std::string img_ident = SanitizeIdent(img->get_name());
        out << pad << "# ==== image: " << img->get_name()
            << "   ModuleBase " << Hex(img->get_module_base())
            << "   ImageRVA " << Hex(img->get_image_rva()) << "\n";
        out << pad << "class " << img_ident << ":\n";
        out << pad << "    MODULE_BASE = " << Hex(img->get_module_base()) << "\n";
        out << pad << "    IMAGE_RVA   = " << Hex(img->get_image_rva())   << "\n\n";
        for (auto* cls : img->get_classes()) {
            WriteClassPython(out, cls, indent + 1);
        }
        out << "\n";
    }

    // ---- JSON ----

    void WriteClassJson(std::ostream& out, RridClass* cls, int indent, bool& first_child) {
        const std::string pad   = Indent(indent);
        const std::string inner = Indent(indent + 1);
        const bool is_enum      = cls->is_enum();

        if (!first_child) out << ",\n";
        first_child = false;

        out << pad << "{\n";
        out << inner << "\"name\": \"" << JsonEscape(cls->get_name()) << "\",\n";
        out << inner << "\"namespace\": \"" << JsonEscape(cls->get_namespace()) << "\",\n";
        out << inner << "\"fullName\": \"" << JsonEscape(ClassFullName(cls)) << "\",\n";
        out << inner << "\"kind\": \"" << (is_enum ? "enum" : (cls->is_valuetype() ? "struct" : "class")) << "\",\n";
        out << inner << "\"classRva\": " << HexJson(cls->get_class_rva()) << ",\n";

        const std::string parent = cls->get_parent_full_name();
        if (!parent.empty()) {
            out << inner << "\"parent\": \"" << JsonEscape(parent) << "\",\n";
        }
        const auto& ifaces = cls->get_interface_full_names();
        if (!ifaces.empty()) {
            out << inner << "\"interfaces\": [";
            for (size_t i = 0; i < ifaces.size(); ++i) {
                if (i) out << ", ";
                out << "\"" << JsonEscape(ifaces[i]) << "\"";
            }
            out << "],\n";
        }
        if (cls->is_generic()) {
            out << inner << "\"isGeneric\": true,\n";
        }

        out << inner << "\"fields\": [";
        auto fields = cls->get_fields();
        bool first_field = true;
        for (auto* f : fields) {
            if (!first_field) out << ',';
            first_field = false;
            const bool is_static = f->is_static();
            out << "\n" << inner << "  {";
            out << "\"name\": \"" << JsonEscape(f->get_name()) << "\", ";
            out << "\"type\": \"" << JsonEscape(f->get_type()) << "\", ";
            out << "\"kind\": \"" << (is_enum ? "enumValue" : (is_static ? "static" : "instance")) << "\", ";
            if (is_enum) {
                out << "\"value\": " << f->get_offset() << ", ";
            } else if (is_static) {
                out << "\"offset\": " << HexJson(f->get_static_rva()) << ", ";
            } else {
                out << "\"offset\": " << HexJson(f->get_offset()) << ", ";
            }
            out << "\"signature\": \"" << JsonEscape(BuildFieldSignature(f)) << "\"}";
        }
        if (!fields.empty()) out << "\n" << inner;
        out << "],\n";

        out << inner << "\"methods\": [";
        auto methods = cls->get_methods();
        bool first_method = true;
        for (auto* m : methods) {
            if (!first_method) out << ',';
            first_method = false;
            out << "\n" << inner << "  {";
            out << "\"name\": \"" << JsonEscape(m->get_name()) << "\", ";
            out << "\"paramCount\": " << m->get_param_count() << ", ";
            out << "\"rva\": " << HexJson(m->get_method_rva()) << ", ";
            if (m->get_method_info_rva()) {
                out << "\"methodInfoRva\": " << HexJson(m->get_method_info_rva()) << ", ";
            }
            {
                uint32_t bodySize = 0;
                const std::string bodyHex = CaptureMethodBodyHex(m->get_address(), bodySize);
                if (bodySize && !bodyHex.empty()) {
                    out << "\"bodySize\": " << bodySize << ", ";
                    out << "\"bodyHex\": \"" << bodyHex << "\", ";
                }
            }
            out << "\"signature\": \"" << JsonEscape(BuildSignature(m)) << "\"}";
        }
        if (!methods.empty()) out << "\n" << inner;
        out << "],\n";

        out << inner << "\"nestedTypes\": [";
        auto nested = cls->get_nested_types();
        bool first_nested = true;
        for (auto* nested_cls : nested) {
            WriteClassJson(out, nested_cls, indent + 2, first_nested);
        }
        if (!nested.empty()) out << "\n" << inner;
        out << "]\n";
        out << pad << "}";
    }

    void WriteImageJson(std::ostream& out, RridImage* img, int indent, bool& first_image) {
        const std::string pad   = Indent(indent);
        const std::string inner = Indent(indent + 1);

        if (!first_image) out << ",\n";
        first_image = false;

        out << pad << "{\n";
        out << inner << "\"name\": \"" << JsonEscape(img->get_name()) << "\",\n";
        out << inner << "\"moduleBase\": " << HexJson(img->get_module_base()) << ",\n";
        out << inner << "\"imageRva\": " << HexJson(img->get_image_rva()) << ",\n";
        out << inner << "\"classes\": [";

        bool first_class = true;
        for (auto* cls : img->get_classes()) {
            WriteClassJson(out, cls, indent + 2, first_class);
        }
        if (!img->get_classes().empty()) out << "\n" << inner;
        out << "]\n";
        out << pad << "}";
    }

    bool WriteFormat(const std::filesystem::path& path,
                     const std::vector<RridImage*>& images,
                     const std::function<void(std::ostream&, RridImage*, int)>& write_image,
                     const std::function<void(std::ostream&)>& write_preamble,
                     const std::function<void(std::ostream&)>& write_open,
                     const std::function<void(std::ostream&)>& write_close) {

        std::ofstream out(path);
        if (!out.is_open()) {
            return false;
        }

        write_preamble(out);
        write_open(out);
        for (auto* img : images) {
            write_image(out, img, 0);
        }
        write_close(out);
        out.close();
        return true;
    }

    bool WriteJson(const std::filesystem::path& path, const std::vector<RridImage*>& images) {
        std::ofstream out(path);
        if (!out.is_open()) {
            return false;
        }

        out << "{\n";
        out << "  \"timestamp\": \"" << JsonEscape(CurrentTimestamp()) << "\",\n";
        out << "  \"module\": \"" << JsonEscape(rrid::get_module_name()) << "\",\n";
        out << "  \"spooferBackend\": \"" << JsonEscape(rrid::get_spoofer_backend()) << "\",\n";
        out << "  \"images\": [";

        bool first_image = true;
        for (auto* img : images) {
            WriteImageJson(out, img, 2, first_image);
        }

        if (!images.empty()) out << "\n  ";
        out << "]\n}\n";
        out.close();
        return true;
    }

    bool WriteIndexJson(const std::filesystem::path& path, const IndexCollector& index) {
        std::ofstream out(path);
        if (!out.is_open()) {
            return false;
        }

        out << "{\n";
        out << "  \"timestamp\": \"" << JsonEscape(CurrentTimestamp()) << "\",\n";
        out << "  \"module\": \"" << JsonEscape(rrid::get_module_name()) << "\",\n";
        out << "  \"spooferBackend\": \"" << JsonEscape(rrid::get_spoofer_backend()) << "\",\n";
        out << "  \"entries\": [";

        for (size_t i = 0; i < index.entries.size(); ++i) {
            const auto& e = index.entries[i];
            if (i) out << ',';
            out << "\n    {";
            out << "\"kind\": \"" << JsonEscape(e.kind) << "\", ";
            out << "\"fullName\": \"" << JsonEscape(e.fullName) << "\", ";
            out << "\"symbol\": \"" << JsonEscape(e.symbol) << "\", ";
            out << "\"image\": \"" << JsonEscape(e.image) << "\"";
            if (!e.signature.empty()) {
                out << ", \"signature\": \"" << JsonEscape(e.signature) << "\"";
            }
            if (e.rva) {
                out << ", \"rva\": " << HexJson(e.rva);
            }
            if (e.offset) {
                out << ", \"offset\": " << HexJson(e.offset);
            }
            if (e.methodInfoRva) {
                out << ", \"methodInfoRva\": " << HexJson(e.methodInfoRva);
            }
            out << "}";
        }

        if (!index.entries.empty()) out << "\n  ";
        out << "]\n}\n";
        out.close();
        return true;
    }

    bool WritePerImageHeaders(const std::filesystem::path& images_dir,
                              const std::vector<RridImage*>& images) {
        std::error_code ec;
        std::filesystem::create_directories(images_dir, ec);

        for (auto* img : images) {
            const auto path = images_dir / ImageDumpFileName(img->get_name());
            std::ofstream out(path);
            if (!out.is_open()) {
                return false;
            }
            out << "// IL2CPP dump - " << CurrentTimestamp() << "\n";
            out << "// image: " << img->get_name() << "\n";
            out << "// values are RVAs / offsets vs the image module base.\n\n";
            out << "namespace GameDump\n{\n\n";
            WriteImageCSharp(out, img, 0);
            out << "}\n";
            out.close();
        }
        return true;
    }

    void WriteReadme(const std::filesystem::path& path) {
        std::ofstream out(path);
        if (!out.is_open()) {
            return;
        }

        out << "IL2CPP Dump - " << CurrentTimestamp() << "\n";
        out << "================================\n\n";
        out << "This folder contains the same IL2CPP metadata in multiple formats.\n";
        out << "Pick whichever file matches your project language.\n\n";
        out << "Files:\n";
        out << "  GameDump.hpp  - C/C++   (#include and use constexpr offsets)\n";
        out << "  GameDump.cs   - C#      (reference constants / tooling)\n";
        out << "  GameDump.rs   - Rust    (pub const values in nested modules)\n";
        out << "  GameDump.py   - Python  (class attributes for scripting)\n";
        out << "  GameDump.json - JSON    (for tools, scripts, or custom parsers)\n";
        out << "  Index.json    - flat search index (methods, fields, classes)\n";
        out << "  images/       - per-assembly C# files\n\n";
        out << "Suffix guide:\n";
        out << "  *_RVA on methods                = offset from GameAssembly.dll base\n";
        out << "  *_StaticOffset on static fields = offset into the class static-field block\n";
        out << "  *_Offset on instance fields    = offset from the object pointer\n";
        out << "  ClassRVA / CLASS_RVA           = Il2CppClass* address offset\n";
    }

}

bool GameDumper::DumpAll(const std::string& output_dir,
                         std::function<void(const std::string&)> logCallback) {

    auto log = [&](const std::string& msg) {
        if (logCallback) logCallback(msg);
        else std::cout << msg << std::endl;
    };

    const std::string game = dump_util::GameNameFromCurrentProcess();
    const auto t0 = std::chrono::steady_clock::now();
    log(std::string("[*] game: ") + game + "  dumper v" + DUMPER_VERSION +
        " runtime DLL (" + dump_util::DumperArchLabel() + ")");

    bool ready = false;
    std::string last_error;
    for (int attempt = 0; attempt < 120; ++attempt) {
        if (attempt > 0) {
            if (attempt % 10 == 0) {
                log("[*] waiting for IL2CPP (" + std::to_string(attempt + 1) + "/120): " + last_error);
            }
            Sleep(500);
        }
        if (rrid::init()) {
            ready = true;
            break;
        }
        last_error = rrid::get_init_error();
    }
    if (!ready) {
        log("[!] rrid::init failed: " + last_error);
        log("[!] module: " + rrid::get_module_name());
        log("[!] GameAssembly loaded: " + std::string(GetModuleHandleA("GameAssembly.dll") ? "yes" : "no"));
        log("[!] UserAssembly loaded: " + std::string(GetModuleHandleA("UserAssembly.dll") ? "yes" : "no"));
        log("[!] UnityPlayer loaded: " + std::string(GetModuleHandleA("UnityPlayer.dll") ? "yes" : "no"));
        dump_util::LogDumpFailureHelp(log, game, "runtime DLL", last_error, true, true);
        return false;
    }
    log("[+] rrid ready (module: " + rrid::get_module_name() +
        ", spoofer: " + std::string(rrid::get_spoofer_backend()) +
        ", api scan: " + std::string(rrid::get_api_scan_path()) + ")");

    std::filesystem::path dir(output_dir);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    auto images = rrid::get_images();
    if (images.empty()) {
        log("[!] no IL2CPP images — inject later (after main menu) or check module detection");
        dump_util::LogDumpFailureHelp(log, game, "runtime DLL",
                                      "no IL2CPP images after init", true, true);
        return false;
    }
    log("[*] " + std::to_string(images.size()) + " images");

    size_t i = 0;
    for (auto* img : images) {
        ++i;
        log("[*] (" + std::to_string(i) + "/" + std::to_string(images.size()) +
            ") " + img->get_name());
    }

    const auto cpp_path    = dir / "GameDump.hpp";
    const auto cs_path     = dir / "GameDump.cs";
    const auto rs_path     = dir / "GameDump.rs";
    const auto py_path     = dir / "GameDump.py";
    const auto json_path   = dir / "GameDump.json";
    const auto index_path  = dir / "Index.json";
    const auto readme_path = dir / "README.txt";
    const auto images_dir  = dir / "images";

    IndexCollector index;
    log("[*] writing C++...");
    if (!WriteFormat(cpp_path, images,
        [&index](std::ostream& out, RridImage* img, int indent) { WriteImageCpp(out, img, indent, &index); },
        [](std::ostream& out) {
            out << "// IL2CPP dump - " << CurrentTimestamp() << "\n";
            out << "// values are RVAs / offsets vs the image module base.\n";
            out << "#pragma once\n#include <cstdint>\n\n";
        },
        [](std::ostream& out) { out << "namespace GameDump {\n\n"; },
        [](std::ostream& out) { out << "} // GameDump\n"; })) {
        log("[!] cant open " + cpp_path.string());
        return false;
    }

    log("[*] writing C#...");
    if (!WriteFormat(cs_path, images,
        [](std::ostream& out, RridImage* img, int indent) { WriteImageCSharp(out, img, indent); },
        [](std::ostream& out) {
            out << "// IL2CPP dump - " << CurrentTimestamp() << "\n";
            out << "// values are RVAs / offsets vs the image module base.\n\n";
        },
        [](std::ostream& out) { out << "namespace GameDump\n{\n\n"; },
        [](std::ostream& out) { out << "}\n"; })) {
        log("[!] cant open " + cs_path.string());
        return false;
    }

    log("[*] writing Rust...");
    if (!WriteFormat(rs_path, images,
        [](std::ostream& out, RridImage* img, int indent) { WriteImageRust(out, img, indent); },
        [](std::ostream& out) {
            out << "// IL2CPP dump - " << CurrentTimestamp() << "\n";
            out << "// values are RVAs / offsets vs the image module base.\n\n";
        },
        [](std::ostream& out) { out << "pub mod gamedump {\n\n"; },
        [](std::ostream& out) { out << "}\n"; })) {
        log("[!] cant open " + rs_path.string());
        return false;
    }

    log("[*] writing Python...");
    if (!WriteFormat(py_path, images,
        [](std::ostream& out, RridImage* img, int indent) { WriteImagePython(out, img, indent); },
        [](std::ostream& out) {
            out << "# IL2CPP dump - " << CurrentTimestamp() << "\n";
            out << "# values are RVAs / offsets vs the image module base.\n\n";
        },
        [](std::ostream& out) { out << "class GameDump:\n\n"; },
        [](std::ostream& out) { (void)out; })) {
        log("[!] cant open " + py_path.string());
        return false;
    }

    log("[*] writing JSON...");
    if (!WriteJson(json_path, images)) {
        log("[!] cant open " + json_path.string());
        return false;
    }

    log("[*] writing index...");
    if (!WriteIndexJson(index_path, index)) {
        log("[!] cant open " + index_path.string());
        return false;
    }

    log("[*] writing per-image headers...");
    if (!WritePerImageHeaders(images_dir, images)) {
        log("[!] cant write " + images_dir.string());
        return false;
    }

    WriteReadme(readme_path);

    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    log("[+] wrote " + dir.string());
    log("    GameDump.hpp  (C++)");
    log("    GameDump.cs   (C#)");
    log("    GameDump.rs   (Rust)");
    log("    GameDump.py   (Python)");
    log("    GameDump.json (JSON)");
    log("    Index.json    (search index)");
    log("    images/       (per-assembly C#)");
    log("    README.txt");
    log("[+] dump summary");
    log("    game    : " + game);
    log("    images  : " + std::to_string(images.size()));
    log("    index   : " + std::to_string(index.entries.size()) + " entries");
    log("    output  : " + dir.string());
    log("    time    : " + std::to_string(ms) + " ms");
    return true;
}
