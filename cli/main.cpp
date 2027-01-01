// Topological sort (Kahn) for the Toposort 4D component. Protocol 1.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#endif

#if defined(__GNUC__) || defined(__clang__)
#define PREFETCH(p) __builtin_prefetch(p)
#elif defined(_M_X64)
#include <xmmintrin.h>
#define PREFETCH(p) _mm_prefetch(reinterpret_cast<const char*>(p), _MM_HINT_T0)
#else
#define PREFETCH(p) ((void)0)
#endif

namespace {
constexpr const char* kVersion = "21.0.0";
constexpr std::size_t kMax = 0x7fffffff;     // nodes and edges
constexpr std::size_t kGrain = 1u << 16;     // edges in a level before threads pay off

struct Failure : std::runtime_error {
    const char* code;
    Failure(const char* c, const char* m) : std::runtime_error(m), code(c) {}
};
[[noreturn]] void bad(const char* m) { throw Failure("invalid_input", m); }

struct Edge { uint32_t from, to; };

// ---------- core ----------
struct Sorted {
    std::vector<uint32_t> order;   // acyclic: topological order; else: one cycle
    std::vector<uint32_t> levels;  // order[levels[i] .. levels[i+1]) is level i
    bool acyclic = true;
};

// Every unsorted node still has an unsorted predecessor, so walking
// predecessors from any of them must enter a cycle.
std::vector<uint32_t> find_cycle(uint32_t n, const std::vector<Edge>& edges,
                                 const std::atomic<uint32_t>* indeg) {
    std::vector<uint32_t> pred(n, UINT32_MAX);
    for (const Edge& e : edges)
        if (indeg[e.from].load(std::memory_order_relaxed) && indeg[e.to].load(std::memory_order_relaxed))
            pred[e.to] = e.from;
    uint32_t v = 0;
    while (indeg[v].load(std::memory_order_relaxed) == 0) ++v;
    std::vector<char> seen(n, 0);
    while (!seen[v]) { seen[v] = 1; v = pred[v]; }
    std::vector<uint32_t> cycle{v};
    for (uint32_t u = pred[v]; u != v; u = pred[u]) cycle.push_back(u);
    std::reverse(cycle.begin(), cycle.end());  // now follows edge direction
    return cycle;
}

Sorted kahn(uint32_t n, const std::vector<Edge>& edges, unsigned threads) {
    const std::size_t m = edges.size();
    // Compressed sparse row adjacency: two flat arrays, built by counting sort.
    std::vector<uint32_t> start(std::size_t(n) + 1, 0), target(m);
    std::unique_ptr<std::atomic<uint32_t>[]> indeg(new std::atomic<uint32_t>[n]);
    for (uint32_t i = 0; i < n; ++i) indeg[i].store(0, std::memory_order_relaxed);
    auto load = [&](uint32_t v) { return indeg[v].load(std::memory_order_relaxed); };
    for (std::size_t i = 0; i < m; ++i) {
        if (i + 16 < m) { PREFETCH(&start[edges[i + 16].from]); PREFETCH(&indeg[edges[i + 16].to]); }
        ++start[edges[i].from + 1];
        indeg[edges[i].to].store(load(edges[i].to) + 1, std::memory_order_relaxed);
    }
    for (uint32_t i = 0; i < n; ++i) start[i + 1] += start[i];
    {
        std::vector<uint32_t> cursor(start.begin(), start.end() - 1);
        for (std::size_t i = 0; i < m; ++i) {
            if (i + 16 < m) PREFETCH(&cursor[edges[i + 16].from]);
            target[cursor[edges[i].from]++] = edges[i].to;
        }
    }

    Sorted out;
    std::vector<uint32_t>& order = out.order;  // doubles as the queue
    order.resize(n);
    std::size_t tail = 0;
    for (uint32_t i = 0; i < n; ++i) if (load(i) == 0) order[tail++] = i;
    out.levels.push_back(0);

    for (std::size_t begin = 0; begin < tail;) {
        const std::size_t end = tail;
        std::size_t work = 0;
        for (std::size_t i = begin; i < end; ++i) work += start[order[i] + 1] - start[order[i]];
        const bool big = work >= kGrain;

        if (!big || threads < 2) {
            // No atomic read-modify-write here: relaxed load/store is a plain mov.
            for (std::size_t i = begin; i < end; ++i) {
                if (i + 8 < end) PREFETCH(&start[order[i + 8]]);
                if (i + 4 < end) PREFETCH(target.data() + start[order[i + 4]]);
                const uint32_t u = order[i];
                for (uint32_t k = start[u], stop = start[u + 1]; k < stop; ++k) {
                    if (k + 12 < stop) PREFETCH(&indeg[target[k + 12]]);
                    const uint32_t v = target[k];
                    const uint32_t d = load(v) - 1;
                    indeg[v].store(d, std::memory_order_relaxed);
                    if (d == 0) order[tail++] = v;
                }
            }
        } else {
            std::vector<std::vector<uint32_t>> ready(threads);
            auto visit = [&](std::size_t first, std::size_t last, unsigned t) {
                for (std::size_t i = first; i < last; ++i) {
                    const uint32_t u = order[i];
                    for (uint32_t k = start[u], stop = start[u + 1]; k < stop; ++k) {
                        if (k + 12 < stop) PREFETCH(&indeg[target[k + 12]]);
                        if (indeg[target[k]].fetch_sub(1, std::memory_order_relaxed) == 1)
                            ready[t].push_back(target[k]);
                    }
                }
            };
            // Split the level by edge count, not node count.
            std::vector<std::thread> pool;
            std::size_t first = begin, done = 0;
            for (unsigned t = 0; t + 1 < threads; ++t) {
                std::size_t last = first;
                while (last < end && done < work * (t + 1) / threads) {
                    done += start[order[last] + 1] - start[order[last]];
                    ++last;
                }
                pool.emplace_back(visit, first, last, t);
                first = last;
            }
            visit(first, end, threads - 1);
            for (auto& th : pool) th.join();
            for (const auto& part : ready)
                for (uint32_t v : part) order[tail++] = v;
        }
        // Same output for any thread count: canonicalise after every big level.
        if (big) std::sort(order.begin() + end, order.begin() + tail);
        out.levels.push_back(static_cast<uint32_t>(end));
        begin = end;
    }
    if (tail != n) {
        out.acyclic = false;
        out.order = find_cycle(n, edges, indeg.get());
        out.levels.clear();
    }
    return out;
}

// ---------- JSON input: {"nodes":[id...],"edges":[[a,b] | {"from":a,"to":b}...]} ----------
// An id is an integer or a string. Its raw token is its identity, so strings
// are never unescaped or copied.
class Interner {
    struct Slot { uint32_t id1 = 0, tag = 0; };
    std::vector<Slot> slots = std::vector<Slot>(1024);
    static uint64_t hash(std::string_view s) {
        uint64_t h = 1469598103934665603ull;
        for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
        return h ^ (h >> 32);
    }
    void grow() {
        std::vector<Slot> next(slots.size() * 2);
        const std::size_t mask = next.size() - 1;
        for (const Slot& s : slots) {
            if (!s.id1) continue;
            std::size_t i = hash(names[s.id1 - 1]) & mask;
            while (next[i].id1) i = (i + 1) & mask;
            next[i] = s;
        }
        slots.swap(next);
    }
public:
    std::vector<std::string_view> names;
    uint32_t id(std::string_view s) {
        const uint64_t h = hash(s);
        const uint32_t tag = static_cast<uint32_t>(h >> 16);
        const std::size_t mask = slots.size() - 1;
        std::size_t i = h & mask;
        for (; slots[i].id1; i = (i + 1) & mask)
            if (slots[i].tag == tag && names[slots[i].id1 - 1] == s) return slots[i].id1 - 1;
        if (names.size() >= kMax) throw Failure("limit_exceeded", "too many nodes");
        names.push_back(s);
        const uint32_t result = static_cast<uint32_t>(names.size() - 1);
        slots[i] = {result + 1, tag};
        if (names.size() * 2 > slots.size()) grow();
        return result;
    }
};

class Parser {
    const char* p;
    const char* end;
    Interner& ids;
    void space() { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; }
    bool eat(char c) { space(); if (p < end && *p == c) { ++p; return true; } return false; }
    void need(char c) { if (!eat(c)) bad("malformed JSON graph"); }
    std::string_view string() {
        space();
        const char* s = p;
        if (p >= end || *p != '"') bad("expected a string");
        for (++p; p < end && *p != '"'; ++p) {
            if (static_cast<unsigned char>(*p) < 0x20) bad("control character in string");
            if (*p == '\\' && ++p >= end) break;
        }
        if (p >= end) bad("unterminated string");
        ++p;
        return {s, static_cast<std::size_t>(p - s)};
    }
    uint32_t node() {
        space();
        if (p < end && *p == '"') return ids.id(string());
        const char* s = p;
        if (p < end && *p == '-') ++p;
        const char* digits = p;
        while (p < end && *p >= '0' && *p <= '9') ++p;
        if (p == digits || (*digits == '0' && p - digits > 1) ||
            (p < end && (*p == '.' || *p == 'e' || *p == 'E')))
            bad("node id must be an integer or a string");
        return ids.id({s, static_cast<std::size_t>(p - s)});
    }
    Edge edge() {
        Edge e{};
        if (eat('[')) { e.from = node(); need(','); e.to = node(); need(']'); return e; }
        need('{');
        unsigned seen = 0;
        do {
            const auto key = string();
            need(':');
            const unsigned bit = key == "\"from\"" ? 1u : key == "\"to\"" ? 2u : 0u;
            if (!bit || (seen & bit)) bad("an edge object needs exactly from and to");
            (bit == 1 ? e.from : e.to) = node();
            seen |= bit;
        } while (eat(','));
        need('}');
        if (seen != 3) bad("an edge object needs exactly from and to");
        return e;
    }
    template <class F> void list(F item) {
        need('[');
        if (eat(']')) return;
        do item(); while (eat(','));
        need(']');
    }
public:
    Parser(const std::string& text, Interner& i)
        : p(text.data()), end(text.data() + text.size()), ids(i) {
        if (end - p >= 3 && std::memcmp(p, "\xEF\xBB\xBF", 3) == 0) p += 3;
    }
    std::vector<Edge> graph() {
        std::vector<Edge> edges;
        bool have = false;
        need('{');
        do {
            const auto key = string();
            need(':');
            if (key == "\"nodes\"") list([&] { node(); });
            else if (key == "\"edges\"" && !have) {
                have = true;
                list([&] {
                    if (edges.size() >= kMax) throw Failure("limit_exceeded", "too many edges");
                    edges.push_back(edge());
                });
            } else bad("unknown or repeated key");
        } while (eat(','));
        need('}');
        space();
        if (p != end || !have) bad("malformed JSON graph");
        return edges;
    }
};

// ---------- files ----------
using Path = std::filesystem::path;

template <class Container> Container read_file(const Path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw Failure("io_error", "cannot open input");
    const std::streamoff size = in.tellg();
    if (size < 0 || size % sizeof(typename Container::value_type)) bad("input size is invalid");
    Container data;
    data.resize(size / sizeof(typename Container::value_type));
    in.seekg(0);
    if (size && !in.read(reinterpret_cast<char*>(&data[0]), size))
        throw Failure("io_error", "cannot read input");
    return data;
}

// "-" as --input reads the whole payload from standard input. Binary mode
// expects the same little-endian Int32 edge pairs as a file.
std::string read_stdin() {
    std::string data;
    char buffer[65536];
    while (std::cin) {
        std::cin.read(buffer, sizeof buffer);
        data.append(buffer, static_cast<std::size_t>(std::cin.gcount()));
    }
    if (std::cin.bad()) throw Failure("io_error", "cannot read input");
    return data;
}

void write_file(const Path& path, const void* data, std::size_t size) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    out.close();
    if (!out) throw Failure("io_error", "cannot write output");
}

// ---------- commands ----------
int run(const std::vector<std::string>& args) {
    if (args.size() == 1 && args[0] == "--version") {
        std::cout << "{\"protocol\":1,\"version\":\"" << kVersion << "\"}\n";
        return 0;
    }
    const Failure usage("invalid_arguments",
        "expected sort --format json|int32 --input F --output F [--nodes N --levels F] [--threads N]");
    if (args.empty() || args[0] != "sort" || args.size() % 2 == 0) throw usage;
    std::string format, input, output, levels, nodes, threadText;
    for (std::size_t i = 1; i < args.size(); i += 2) {
        std::string* slot = args[i] == "--format" ? &format : args[i] == "--input" ? &input :
            args[i] == "--output" ? &output : args[i] == "--levels" ? &levels :
            args[i] == "--nodes" ? &nodes : args[i] == "--threads" ? &threadText : nullptr;
        if (!slot || !slot->empty() || args[i + 1].empty()) throw usage;
        *slot = args[i + 1];
    }
    auto number = [&](const std::string& s, uint64_t max) {
        uint64_t v = 0;
        for (char c : s) {
            if (c < '0' || c > '9' || (v = v * 10 + (c - '0')) > max) throw usage;
        }
        return v;
    };
    const bool binary = format == "int32";
    if ((!binary && format != "json") || input.empty() || output.empty() ||
        (binary && nodes.empty()) || (!binary && (!nodes.empty() || !levels.empty()))) throw usage;
    unsigned threads = threadText.empty() ? 0 : static_cast<unsigned>(number(threadText, 64));
    if (!threads) {  // auto: atomics cost more than they save on very few cores
        const unsigned hw = std::thread::hardware_concurrency();
        threads = hw >= 4 ? std::min(hw, 8u) : 1;
    }

    Interner ids;
    std::string text;
    std::vector<Edge> edges;
    uint32_t n = 0;
    if (binary) {  // little-endian int32 pairs, ids 0 .. nodes-1
        n = static_cast<uint32_t>(number(nodes, kMax));
        if (input == "-") {
            const std::string raw = read_stdin();
            if (raw.size() % sizeof(Edge)) bad("input size is invalid");
            edges.resize(raw.size() / sizeof(Edge));
            if (!raw.empty()) std::memcpy(edges.data(), raw.data(), raw.size());
        } else {
            edges = read_file<std::vector<Edge>>(std::filesystem::u8path(input));
        }
        if (edges.size() > kMax) throw Failure("limit_exceeded", "too many edges");
        for (const Edge& e : edges)
            if (e.from >= n || e.to >= n) bad("edge endpoint outside 0..nodes-1");
    } else {
        text = input == "-" ? read_stdin() : read_file<std::string>(std::filesystem::u8path(input));
        edges = Parser(text, ids).graph();
        n = static_cast<uint32_t>(ids.names.size());
    }
    const Sorted result = kahn(n, edges, threads);

    // "-" as --output suppresses the result file; stdout still carries only
    // the summary envelope, so a caller can inspect the counts without paths.
    const bool discard = output == "-";
    const Path out = discard ? Path() : std::filesystem::u8path(output);
    if (binary) {
        if (!discard) write_file(out, result.order.data(), result.order.size() * 4);
        if (!levels.empty() && levels != "-")
            write_file(std::filesystem::u8path(levels), result.levels.data(), result.levels.size() * 4);
    } else if (!discard) {
        std::string json = "{\"order\":[";
        for (std::size_t i = 0; i < result.order.size(); ++i) {
            if (i) json += ',';
            json += ids.names[result.order[i]];
        }
        json += "],\"levels\":[";
        for (std::size_t i = 0; i < result.levels.size(); ++i) {
            if (i) json += ',';
            json += std::to_string(result.levels[i]);
        }
        json += "]}";
        write_file(out, json.data(), json.size());
    }
    std::cout << "{\"protocol\":1,\"acyclic\":" << (result.acyclic ? "true" : "false")
              << ",\"nodes\":" << n << ",\"edges\":" << edges.size() << "}\n";
    return 0;
}

int guarded(const std::vector<std::string>& args) {
    try {
        return run(args);
    } catch (const Failure& f) {
        std::cerr << "{\"protocol\":1,\"error\":{\"code\":\"" << f.code
                  << "\",\"message\":\"" << f.what() << "\"}}\n";
    } catch (const std::bad_alloc&) {
        std::cerr << "{\"protocol\":1,\"error\":{\"code\":\"out_of_memory\",\"message\":\"graph does not fit in memory\"}}\n";
    } catch (const std::exception&) {
        std::cerr << "{\"protocol\":1,\"error\":{\"code\":\"internal\",\"message\":\"unexpected failure\"}}\n";
    }
    return 2;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[i], -1, nullptr, 0, nullptr, nullptr);
        if (size == 0) return guarded({});
        std::string s(size, '\0');
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[i], -1, &s[0], size, nullptr, nullptr);
        s.pop_back();
        args.push_back(std::move(s));
    }
    return guarded(args);
}
#else
int main(int argc, char* argv[]) {
    return guarded(std::vector<std::string>(argv + 1, argv + argc));
}
#endif
