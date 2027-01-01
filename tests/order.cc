// color UNITS OUT weight:file.runs ...    finds places in the instruction cache for the program's busy pieces
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include <random>
using namespace std;
struct Unit { uint32_t at, size; string name; int color; long heat; vector<int> lines; };
int main(int c, char **v) {
    vector<Unit> U; { FILE *f = fopen(v[1], "r"); unsigned a, s, al; char n[300]; while (fscanf(f, "%x %x %u %299s", &a, &s, &al, n) == 4) U.push_back({a, s, n, 0, 0, {}}); fclose(f); }
    sort(U.begin(), U.end(), [](const Unit &a, const Unit &b) { return a.at < b.at; });
    auto find = [&](uint32_t a) { int lo = 0, hi = U.size(); while (hi - lo > 1) { int m = (lo + hi) / 2; if (U[m].at <= a) lo = m; else hi = m; } return a >= U[lo].at && a < U[lo].at + U[lo].size ? lo : -1; };
    struct Trace { vector<int> t; double w; int frames; string name; };
    vector<Trace> T; map<pair<int, uint32_t>, int> ids; vector<pair<int, uint32_t>> what;      // unit (or -1), line in it (or address / 32)
    auto id = [&](int u, uint32_t l) { auto k = make_pair(u, l); auto i = ids.find(k); if (i != ids.end()) return i->second; int n = what.size(); ids[k] = n; what.push_back(k); return n; };
    for (int i = 3; i < c; i++) {
        Trace tr; char *q; tr.w = strtod(v[i], &q); q++; tr.name = q; tr.frames = 0; FILE *f = fopen(q, "rb"); uint32_t r[2]; int last = -1;
        while (fread(r, 4, 2, f) == 2) {
            if (!r[0]) { tr.frames++; continue; }
            int u = find(r[0]); uint32_t o = u >= 0 ? r[0] - (U[u].at & ~31u) : r[0];
            // a piece starts at the beginning of a line from now on
            if (u >= 0) o = r[0] - U[u].at;
            for (uint32_t l = o >> 5; l <= (o + r[1] * 4 - 4) >> 5; l++) { int k = id(u, l); if (k != last) tr.t.push_back(k); last = k; }
        }
        fclose(f); T.push_back(tr);
    }
    int N = what.size();
    for (int i = 0; i < N; i++) if (what[i].first >= 0) U[what[i].first].lines.push_back(i);
    double sum = 0; for (auto &t : T) sum += t.w;
    vector<double> W; for (auto &t : T) W.push_back(t.w / sum / t.frames);
    for (auto &t : T) for (int k : t.t) if (what[k].first >= 0) U[what[k].first].heat++;
    vector<int> hot; for (size_t i = 0; i < U.size(); i++) if (U[i].heat) hot.push_back(i);
    sort(hot.begin(), hot.end(), [&](int a, int b) { return U[a].heat > U[b].heat; });
    vector<int> set(N);
    auto place = [&]() { for (int i = 0; i < N; i++) set[i] = (what[i].first >= 0 ? U[what[i].first].color + what[i].second : what[i].second) & 511; };
    auto cost = [&](bool say) {
        double all = 0; static int cur[512];
        for (size_t s = 0; s < T.size(); s++) { memset(cur, -1, sizeof cur); long m = 0; for (int k : T[s].t) if (cur[set[k]] != k) { m++; cur[set[k]] = k; }
            if (say) printf("  %s %.0f", T[s].name.substr(T[s].name.rfind('/') + 1).c_str(), (double)m / T[s].frames); all += m * W[s]; }
        if (say) printf("  weighted %.0f\n", all);
        return all; };
    // as it is now
    { vector<int> keep; long n = 0; for (auto &u : U) u.color = u.at >> 5; place(); printf("%d units ran, %d lines, now (starts rounded):", (int)hot.size(), N); cost(true); }
    mt19937 rng(getenv("SEED") ? atoi(getenv("SEED")) : 1);
    int fixed = -1; for (size_t i = 0; i < U.size(); i++) if (U[i].name == "crt0.o:.boot") fixed = i;
    double best = 1e18; vector<int> bestc(U.size());
    auto improve = [&](int u) {
        int L = U[u].lines.size(); static vector<float> C; C.assign((size_t)L * 512, 0);
        vector<int> mine(N, -1); for (int i = 0; i < L; i++) mine[U[u].lines[i]] = i;
        static int content[512], when[512]; vector<int> lastL(L);
        for (size_t s = 0; s < T.size(); s++) {
            float w = W[s]; memset(content, -1, sizeof content); for (int i = 0; i < 512; i++) when[i] = 0; fill(lastL.begin(), lastL.end(), -1); int t = 0;
            for (int k : T[s].t) { t++; int m = mine[k];
                if (m >= 0) { float *c0 = &C[(size_t)m * 512]; int l = lastL[m]; for (int i = 0; i < 512; i++) c0[i] += when[i] > l ? w : 0; lastL[m] = t; }
                else { int i = set[k]; if (content[i] == k) { int t1 = when[i]; for (int l = 0; l < L; l++) if (lastL[l] > t1) C[(size_t)l * 512 + i] += w; } content[i] = k; when[i] = t; } }
        }
        double bv = 1e18; int bc = 0; vector<double> F(512);
        for (int c0 = 0; c0 < 512; c0++) { double f = 0; for (int l = 0; l < L; l++) f += C[(size_t)l * 512 + ((c0 + what[U[u].lines[l]].second) & 511)]; F[c0] = f; if (f < bv) bv = f, bc = c0; }
        if (F[U[u].color & 511] > bv + 1e-9) { U[u].color = bc; for (int k : U[u].lines) set[k] = (bc + what[k].second) & 511; return true; }
        return false; };
    int rounds = getenv("ROUNDS") ? atoi(getenv("ROUNDS")) : 6;
    for (int r = 0; r < rounds; r++) {
        if (r) { for (size_t i = 0; i < U.size(); i++) U[i].color = bestc[i]; int k = 2 + rng() % 6; for (int i = 0; i < k; i++) { int u = hot[rng() % min<size_t>(hot.size(), 40)]; if (u != fixed) U[u].color = rng() & 511; } place(); }
        for (int pass = 0; pass < 4; pass++) { int moved = 0; vector<int> o = hot; if (pass || r) shuffle(o.begin(), o.end(), rng); for (int u : o) if (u != fixed) moved += improve(u); double now = cost(false); if (!moved) break; if (r == 0) { printf("pass %d: %d moved", pass, moved); cost(true); } }
        double now = cost(false);
        if (now < best) { best = now; for (size_t i = 0; i < U.size(); i++) bestc[i] = U[i].color; printf("round %d:", r); cost(true); }
        fflush(stdout);
    }
    FILE *f = fopen(v[2], "w"); for (int u : hot) fprintf(f, "%d %u %ld %s\n", bestc[u] & 511, U[u].size, U[u].heat, U[u].name.c_str()); fclose(f);
}
