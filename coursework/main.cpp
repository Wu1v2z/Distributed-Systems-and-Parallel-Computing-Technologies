#include <boost/multiprecision/cpp_int.hpp>
#include <boost/multiprecision/miller_rabin.hpp>
#include <omp.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using Integer = boost::multiprecision::cpp_int;
using Clock = std::chrono::steady_clock;
using Bits = std::vector<std::uint64_t>;

constexpr std::uint32_t block_size = 16384;
constexpr int batch_blocks = 40;
constexpr int max_batches = 128;

struct BasePrime {
    std::uint32_t prime;
    std::uint32_t root_a;
    std::uint32_t root_b;
};

struct Relation {
    std::uint32_t offset;
    std::vector<std::uint8_t> powers;
};

struct Metrics {
    double total_ms = 0;
    double sieve_ms = 0;
    double matrix_ms = 0;
    std::uint64_t candidates = 0;
    std::size_t relations = 0;
    std::size_t base_size = 0;
    int team = 1;
};

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

std::uint32_t mod_power(std::uint32_t value, std::uint32_t exponent, std::uint32_t p) {
    std::uint64_t result = 1;
    std::uint64_t power = value;
    for (; exponent; exponent >>= 1) {
        if (exponent & 1U) result = result * power % p;
        power = power * power % p;
    }
    return static_cast<std::uint32_t>(result);
}

// Tonelli-Shanks. The caller has checked that a is a nonzero quadratic residue.
std::uint32_t modular_root(std::uint32_t a, std::uint32_t p) {
    if (p % 4 == 3) return mod_power(a, (p + 1) / 4, p);
    std::uint32_t odd = p - 1;
    int order = 0;
    while (odd % 2 == 0) {
        odd /= 2;
        ++order;
    }
    std::uint32_t nonresidue = 2;
    while (mod_power(nonresidue, (p - 1) / 2, p) == 1) ++nonresidue;
    std::uint64_t c = mod_power(nonresidue, odd, p);
    std::uint64_t r = mod_power(a, (odd + 1) / 2, p);
    std::uint64_t t = mod_power(a, odd, p);
    while (t != 1) {
        int i = 0;
        for (auto u = t; u != 1; u = u * u % p) ++i;
        const auto b = mod_power(static_cast<std::uint32_t>(c), 1U << (order - i - 1), p);
        c = std::uint64_t{b} * b % p;
        r = r * b % p;
        t = t * c % p;
        order = i;
    }
    return static_cast<std::uint32_t>(r);
}

std::vector<BasePrime> make_base(const Integer& n, const Integer& start,
                                 std::uint32_t bound, Integer& divisor) {
    std::vector<bool> composite(bound + 1);
    std::vector<BasePrime> base;
    for (std::uint32_t p = 2; p <= bound; ++p) {
        if (composite[p]) continue;
        if (p <= bound / p)
            for (std::uint32_t k = p * p; k <= bound; k += p) composite[k] = true;
        const auto residue = (n % p).convert_to<std::uint32_t>();
        if (residue == 0) {
            divisor = p;
            return base;
        }
        if (p != 2 && mod_power(residue, (p - 1) / 2, p) != 1) continue;
        const auto root = p == 2 ? residue : modular_root(residue, p);
        const auto shift = (start % p).convert_to<std::uint32_t>();
        base.push_back({p, (root + p - shift) % p, (2 * p - root - shift) % p});
    }
    return base;
}

std::vector<Relation> sieve_block(std::uint32_t offset, const Integer& start,
                                  const Integer& n, const std::vector<BasePrime>& base) {
    const Integer x = start + offset;
    const Integer first = x * x - n;
    const auto initial = first.convert_to<std::uint64_t>();
    const auto step = (2 * x).convert_to<std::uint64_t>();
    std::vector<std::uint64_t> residual(block_size);
    for (std::uint64_t i = 0; i < block_size; ++i)
        residual[i] = initial + i * (step + i);

    for (const auto [prime, a, b] : base) {
        const auto shift = offset % prime;
        const auto strike = [&](std::uint32_t root) {
            for (auto i = (root + prime - shift) % prime; i < block_size; i += prime) {
                auto& value = residual[i];
                do {
                    value /= prime;
                } while (value % prime == 0);
            }
        };
        strike(a);
        if (b != a) strike(b);
    }

    std::vector<Relation> result;
    for (std::uint64_t i = 0; i < block_size; ++i) {
        if (residual[i] != 1) continue;
        auto& relation = result.emplace_back(Relation{
            offset + static_cast<std::uint32_t>(i), std::vector<std::uint8_t>(base.size())});
        auto value = initial + i * (step + i);
        for (std::size_t j = 0; j < base.size() && value > 1; ++j) {
            const auto p = base[j].prime;
            while (value % p == 0) {
                ++relation.powers[j];
                value /= p;
            }
        }
    }
    return result;
}

bool bit(const Bits& v, std::size_t i) {
    return ((v[i / 64] >> (i % 64)) & 1U) != 0;
}

void mark(Bits& v, std::size_t i) {
    v[i / 64] |= std::uint64_t{1} << (i % 64);
}

void xor_into(Bits& target, const Bits& source) {
    for (std::size_t i = 0; i < target.size(); ++i) target[i] ^= source[i];
}

Integer gcd(Integer a, Integer b) {
    if (a < 0) a = -a;
    while (b != 0) {
        Integer remainder = a % b;
        a = b;
        b = remainder;
    }
    return a;
}

Integer dependency_factor(const Bits& combination, const std::vector<Relation>& relations,
                          const std::vector<BasePrime>& base, const Integer& start,
                          const Integer& n) {
    Integer x = 1;
    Integer y = 1;
    std::vector<std::uint32_t> sums(base.size());
    for (std::size_t i = 0; i < relations.size(); ++i) {
        if (!bit(combination, i)) continue;
        x = x * (start + relations[i].offset) % n;
        for (std::size_t j = 0; j < base.size(); ++j) sums[j] += relations[i].powers[j];
    }
    for (std::size_t j = 0; j < base.size(); ++j) {
        if (sums[j] % 2 != 0) throw std::logic_error("GF(2) dependency has an odd exponent");
        if (sums[j]) {
            const Integer power = boost::multiprecision::powm(Integer(base[j].prime), sums[j] / 2, n);
            y = y * power % n;
        }
    }
    for (const Integer& difference : {Integer(x - y), Integer(x + y)}) {
        const auto d = gcd(difference, n);
        if (d > 1 && d < n) return d;
    }
    return 0;
}

Integer solve_matrix(const std::vector<Relation>& relations, const std::vector<BasePrime>& base,
                     const Integer& start, const Integer& n) {
    struct Row { Bits parity; Bits combination; };
    std::vector<Row> pivots(base.size());
    for (std::size_t i = 0; i < relations.size(); ++i) {
        Row row{Bits((base.size() + 63) / 64), Bits((relations.size() + 63) / 64)};
        mark(row.combination, i);
        for (std::size_t j = 0; j < base.size(); ++j)
            if (relations[i].powers[j] % 2) mark(row.parity, j);
        bool independent = false;
        for (std::size_t j = 0; j < base.size(); ++j) {
            if (!bit(row.parity, j)) continue;
            if (pivots[j].parity.empty()) {
                pivots[j] = std::move(row);
                independent = true;
                break;
            }
            xor_into(row.parity, pivots[j].parity);
            xor_into(row.combination, pivots[j].combination);
        }
        if (!independent) {
            const auto factor = dependency_factor(row.combination, relations, base, start, n);
            if (factor != 0) return factor;
        }
    }
    return 0;
}

bool is_prime(const Integer& n) {
    if (n < 2) return false;
    if ((n & 1) == 0) return n == 2;
    if (n > std::numeric_limits<std::uint64_t>::max()) {
        std::mt19937_64 rng(std::random_device{}());
        return boost::multiprecision::miller_rabin_test(n, 32, rng);
    }
    Integer odd = n - 1;
    unsigned order = 0;
    while ((odd & 1) == 0) {
        odd >>= 1;
        ++order;
    }
    // These seven Miller-Rabin bases suffice over the unsigned 64-bit domain.
    for (unsigned a : {2U, 325U, 9375U, 28178U, 450775U, 9780504U, 1795265022U}) {
        const Integer base = a % n;
        if (base == 0) continue;
        Integer x = boost::multiprecision::powm(base, odd, n);
        if (x == 1 || x == n - 1) continue;
        for (unsigned i = 1; i < order && x != n - 1; ++i) x = x * x % n;
        if (x != n - 1) return false;
    }
    return true;
}

Integer find_factor(const Integer& n, int threads, std::uint32_t bound, Metrics& metrics) {
    if ((n & 1) == 0) return 2;
    const Integer root = sqrt(n);
    if (root * root == n) return root;
    const Integer start = root + 1;
    Integer divisor = 0;
    const auto base = make_base(n, start, bound, divisor);
    if (divisor != 0) return divisor;
    metrics.base_size = std::max(metrics.base_size, base.size());
    std::vector<Relation> relations;
    for (int batch = 0; batch < max_batches; ++batch) {
        const auto offset = static_cast<std::uint32_t>(batch) * batch_blocks * block_size;
        const Integer last = start + offset + batch_blocks * block_size - 1;
        if (last * last - n > std::numeric_limits<std::uint64_t>::max())
            throw std::runtime_error("64-bit sieve residual limit reached");
        std::vector<std::vector<Relation>> blocks(batch_blocks);
        const auto begin = Clock::now();
        const auto work = [&](int block) {
            blocks[block] = sieve_block(offset + block * block_size, start, n, base);
        };
        if (threads == 0) {
            for (int block = 0; block < batch_blocks; ++block) work(block);
        } else {
            int team = 0;
            #pragma omp parallel num_threads(threads)
            {
                #pragma omp single nowait
                team = omp_get_num_threads();
                #pragma omp for schedule(static)
                for (int block = 0; block < batch_blocks; ++block) work(block);
            }
            metrics.team = team;
        }
        metrics.sieve_ms += elapsed(begin);
        metrics.candidates += batch_blocks * block_size;
        for (auto& block : blocks)
            for (auto& relation : block) relations.push_back(std::move(relation));
        if (relations.size() >= base.size() + 16) {
            const auto matrix_begin = Clock::now();
            divisor = solve_matrix(relations, base, start, n);
            metrics.matrix_ms += elapsed(matrix_begin);
            if (divisor != 0) {
                metrics.relations += relations.size();
                return divisor;
            }
        }
    }
    throw std::runtime_error("sieve search budget exhausted");
}

void factorize(const Integer& n, int threads, std::uint32_t bound,
               Metrics& metrics, std::vector<Integer>& factors) {
    if (n == 1) return;
    if (is_prime(n)) {
        factors.push_back(n);
        return;
    }
    const auto divisor = find_factor(n, threads, bound, metrics);
    factorize(divisor, threads, bound, metrics, factors);
    factorize(n / divisor, threads, bound, metrics, factors);
}

std::uint32_t default_bound(const Integer& n) {
    const auto bits = boost::multiprecision::msb(n) + 1;
    if (bits < 45) return 500;
    if (bits < 66) return 2500;
    if (bits < 79) return 7000;
    return 15000;
}

struct Run {
    std::vector<Integer> factors;
    Metrics metrics;
};

Run measure(const Integer& n, int threads, std::uint32_t bound) {
    Run run;
    const auto begin = Clock::now();
    factorize(n, threads, bound, run.metrics, run.factors);
    std::sort(run.factors.begin(), run.factors.end());
    run.metrics.total_ms = elapsed(begin);
    Integer product = 1;
    for (const auto& factor : run.factors) product *= factor;
    if (product != n || run.factors.empty()) throw std::logic_error("invalid factorization");
    return run;
}

std::string factor_list(const std::vector<Integer>& values) {
    std::string line;
    for (const auto& value : values) {
        if (!line.empty()) line += '*';
        line += value.str();
    }
    return line;
}

void self_test() {
    for (const auto& [n, expected] : std::vector<std::pair<std::string, std::string>>{
             {"2", "2"}, {"65537", "65537"}, {"360", "2*2*2*3*3*5"},
             {"1022117", "1009*1013"}, {"1018081", "1009*1009"},
             {"1000036000099", "1000003*1000033"}}) {
        const Integer input(n);
        const auto serial = measure(input, 0, default_bound(input));
        const auto parallel = measure(input, 4, default_bound(input));
        if (factor_list(serial.factors) != expected || parallel.factors != serial.factors ||
            parallel.metrics.candidates != serial.metrics.candidates ||
            parallel.metrics.relations != serial.metrics.relations)
            throw std::logic_error("self-test failed for " + n);
    }
    std::cout << "6 factorization cases passed in serial and OpenMP modes\n";
}

int parse_small(const std::string& value, int low, int high) {
    std::size_t consumed = 0;
    const auto number = std::stoi(value, &consumed);
    if (consumed != value.size() || number < low || number > high)
        throw std::invalid_argument("option out of range: " + value);
    return number;
}

Integer parse_input(std::string_view decimal) {
    if (decimal.empty() || decimal.size() > 31) throw std::invalid_argument("expected 2 <= N < 2^100");
    Integer n = 0;
    for (const char ch : decimal) {
        if (ch < '0' || ch > '9') throw std::invalid_argument("N must be decimal");
        n = 10 * n + (ch - '0');
    }
    if (n < 2 || boost::multiprecision::msb(n) >= 100)
        throw std::invalid_argument("expected 2 <= N < 2^100");
    return n;
}

int main(int argc, char** argv) try {
    if (argc == 1 || std::string_view(argv[1]) == "--help") {
        std::cout << "qs N [--threads 0..20] [--bound 50..50000] [--repeat 1..10000] [--csv]\n"
                     "0: sequential loop. 1..20: OpenMP team. N is a decimal integer smaller than 2^100.\n"
                     "The bounded educational sieve can report search or residual limits.\n";
        return 0;
    }
    omp_set_dynamic(0);
    if (std::string_view(argv[1]) == "--self-test") {
        self_test();
        return 0;
    }
    const Integer n = parse_input(argv[1]);
    int threads = 0;
    int repeats = 1;
    auto bound = default_bound(n);
    bool csv = false;
    for (int i = 2; i < argc; ++i) {
        const std::string_view option(argv[i]);
        if (option == "--csv") {
            csv = true;
        } else if (option == "--threads" && i + 1 < argc) {
            threads = parse_small(argv[++i], 0, 20);
        } else if (option == "--repeat" && i + 1 < argc) {
            repeats = parse_small(argv[++i], 1, 10000);
        } else if (option == "--bound" && i + 1 < argc) {
            bound = static_cast<std::uint32_t>(parse_small(argv[++i], 50, 50000));
        } else {
            throw std::invalid_argument("invalid option: " + std::string(option));
        }
    }
    for (int trial = 1; trial <= repeats; ++trial) {
        const auto [factors, m] = measure(n, threads, bound);
        const auto list = factor_list(factors);
        const bool probable = factors.back() > std::numeric_limits<std::uint64_t>::max();
        const auto mode = threads == 0 ? "serial" : "openmp";
        std::cout << std::fixed << std::setprecision(6);
        if (csv) {
            std::cout << n << ',' << mode << ',' << threads << ',' << m.team << ',' << bound << ','
                      << m.total_ms << ',' << m.sieve_ms << ',' << m.matrix_ms << ',' << m.candidates
                      << ',' << m.relations << ',' << m.base_size << ',' << list << '\n';
        } else {
            std::cout << "Run " << trial << " | " << mode << " | actual sieve team: " << m.team
                      << " | N = " << n << '\n' << "Factors: " << list
                      << (probable ? " (large factors are probable primes)" : " (verified)")
                      << "\nTotal: " << m.total_ms << " ms | sieve: " << m.sieve_ms
                      << " ms | matrix: " << m.matrix_ms << " ms | candidates: " << m.candidates
                      << " | smooth: " << m.relations << '\n' << std::flush;
        }
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Error: " << e.what() << '\n';
    return 1;
}
