// Orthographic CAD rasterizer. Only geometry and camera parameters are inputs.
// Supersampled Z buffer, per-pixel normals, depth maps for hemispheric
// visibility.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using namespace std;
struct V {
  float x = 0, y = 0, z = 0;
  V operator+(const V &b) const { return {x + b.x, y + b.y, z + b.z}; }
  V operator-(const V &b) const { return {x - b.x, y - b.y, z - b.z}; }
  V operator*(float s) const { return {x * s, y * s, z * s}; }
  float dot(V b) const { return x * b.x + y * b.y + z * b.z; }
  V cross(V b) const {
    return {y * b.z - z * b.y, z * b.x - x * b.z, x * b.y - y * b.x};
  }
  float norm() const { return sqrtf(dot(*this)); }
  V unit() const { return *this * (1.f / max(norm(), 1.e-16f)); }
};
V up = {0, 0, 1};
struct Tri {
  int32_t i[3];
  V n, ns[3];
};
vector<V> verts;
vector<Tri> ts;
// Input: two int32 counts, float32 xyz coordinates, then int32 triangle
// indices.
void load() {
  int32_t n, m;
  cin.read(reinterpret_cast<char *>(&n), sizeof(n));
  cin.read(reinterpret_cast<char *>(&m), sizeof(m));
  if (!cin || n <= 0 || m <= 0)
    throw runtime_error("Empty mesh");
  verts.resize(n);
  ts.resize(m);
  static_assert(sizeof(V) == 3 * sizeof(float));
  if (!cin.read(reinterpret_cast<char *>(verts.data()), n * sizeof(V)))
    throw runtime_error("Incomplete vertex array");
  V lo = verts.front(), hi = lo;
  for (const V &a : verts) {
    if (!isfinite(a.x) || !isfinite(a.y) || !isfinite(a.z))
      throw runtime_error("Non-finite vertex");
    lo = {min(a.x, lo.x), min(a.y, lo.y), min(a.z, lo.z)};
    hi = {max(a.x, hi.x), max(a.y, hi.y), max(a.z, hi.z)};
  }
  V center = (lo + hi) * .5f, d = hi - lo;
  float scale =
      640.f / (1.01f * max((d.x + d.y) / sqrtf(2.f),
                           (d.x + d.y + 2 * d.z) * 4.f / 3.f / sqrtf(6.f)));
  if (!isfinite(scale) || scale <= 0)
    throw runtime_error("Invalid mesh scale");
  for (V &a : verts)
    a = (a - center) * scale;
  vector<vector<pair<V, float>>> normals(n);
  for (auto &t : ts) {
    if (!cin.read(reinterpret_cast<char *>(t.i), sizeof(t.i)))
      throw runtime_error("Incomplete triangle array");
    for (int i : t.i)
      if (i < 0 || i >= n)
        throw runtime_error("Invalid vertex index");
    auto a = verts[t.i[0]];
    t.n = (verts[t.i[1]] - a).cross(verts[t.i[2]] - a).unit();
    for (int j = 0; j < 3; j++) {
      V v = verts[t.i[j]], a = verts[t.i[(j + 1) % 3]] - v,
        b = verts[t.i[(j + 2) % 3]] - v;
      normals[t.i[j]].push_back({t.n, atan2f(a.cross(b).norm(), a.dot(b))});
    }
  }
  // Angle-weight the normals without smoothing over sharp CAD edges.
  for (auto &t : ts)
    for (int j = 0; j < 3; j++) {
      V nn{};
      for (auto p : normals[t.i[j]])
        if (p.first.dot(t.n) > .96f)
          nn = nn + p.first * p.second;
      t.ns[j] = nn.unit();
    }
}
struct Camera {
  V x, y, z;
  Camera(V dir) {
    z = dir.unit();
    x = up.cross(z).unit();
    y = z.cross(x);
  }
  V to(V p) const { return {x.dot(p), y.dot(p), z.dot(p)}; }
  V from(V p) const { return x * p.x + y * p.y + z * p.z; }
};
template <bool lit>
void project(const Camera &cam, int W, int H, float sc, vector<float> &depths,
             vector<V> &ns) {
  fill(depths.begin(), depths.end(), -1.e8f);
  vector<V> ps;
  ps.reserve(verts.size());
  for (auto &p : verts) {
    V v = cam.to(p);
    ps.push_back({v.x * sc + W * .5f - .5f, H * .5f - .5f - v.y * sc, v.z});
  }
  for (const auto &t : ts) {
    if (t.n.dot(cam.z) < 1.e-6f)
      continue;
    V a = ps[t.i[0]], b = ps[t.i[1]], c = ps[t.i[2]];
    int l = max(0, int(ceilf(min({a.x, b.x, c.x})))),
        r = min(W - 1, int(floorf(max({a.x, b.x, c.x}))));
    int top = max(0, int(ceilf(min({a.y, b.y, c.y})))),
        bot = min(H - 1, int(floorf(max({a.y, b.y, c.y}))));
    V e = b - a, f = c - a;
    float det = e.x * f.y - e.y * f.x;
    if (fabs(det) < 1.e-7f)
      continue;
    float ux = f.y / det, uy = -f.x / det, vx = -e.y / det, vy = e.x / det;
    for (int y = top; y <= bot; y++) {
      for (int x = l; x <= r; x++) {
        float u = ux * (x - a.x) + uy * (y - a.y),
              v = vx * (x - a.x) + vy * (y - a.y);
        if (u < -0.00002f || v < -0.00002f || u + v > 1.00002f)
          continue;
        int i = y * W + x;
        float z = a.z + e.z * u + f.z * v;
        if (z <= depths[i])
          continue;
        depths[i] = z;
        if constexpr (lit)
          ns[i] = (t.ns[0] * (1 - u - v) + t.ns[1] * u + t.ns[2] * v).unit();
      }
    }
  }
}
struct Sample {
  V pos, n;
  float sum = 0, occl = 0;
  int index;
};
constexpr int D = 886;
void render(int view) {
  // Match the sign flips and orthographic framing of the original OCC views.
  constexpr int factor = 3, steps = 1152;
  Camera eye(
      {view & 1 ? -1.f : 1.f, view & 2 ? 1.f : -1.f, view & 4 ? -1.f : 1.f});
  int W = 640 * factor, H = 480 * factor;
  vector<float> z(W * H), map(D * D);
  vector<V> ns(W * H);
  project<true>(eye, W, H, factor, z, ns);
  vector<Sample> surf;
  surf.reserve(W * H * 2 / 3);
  V light = eye.from(V{-.56f, .81f, .77f}.unit());
  for (int i = 0; i < W * H; i++)
    if (z[i] > -1e7) {
      V p = eye.from(
          {(i % W + .5f) / factor - 320, 240 - (i / W + .5f) / factor, z[i]});
      surf.push_back({p, ns[i], 0, 0, i});
    }
  if (surf.empty())
    throw runtime_error("No visible faces");
  // Sample a Fibonacci sphere of shadow maps. Weight visible directions
  // by the surface cosine and a broad light fixed relative to the camera.
  for (int k = 0; k < steps; k++) {
    float a = k * 2.39996323f, h = 1 - 2 * (k + .5f) / steps,
          r = sqrtf(1 - h * h);
    V dir = eye.from({r * cosf(a), r * sinf(a), h});
    Camera sh(dir);
    project<false>(sh, D, D, 1.f, map, ns);
    const float wl = max(0.f, dir.dot(light));
    const float energy = 1.f + 1.75f * wl * wl * wl;
    for (auto &s : surf) {
      float c = dir.dot(s.n);
      if (c <= .018f)
        continue;
      V q = sh.to(s.pos);
      int x = int(q.x + D * .5f), y = int(D * .5f - q.y);
      if ((unsigned)x >= D || (unsigned)y >= D)
        continue;
      float delta = map[y * D + x] - q.z;
      float w = c * energy;
      s.sum += w;
      if (delta * c > .84f)
        s.occl += w * (.60f + .40f / (1.f + .00024f * delta * delta));
    }
  }
  // Filter occlusion only within a surface and trace silhouettes and creases.
  vector<float> ao(W * H);
  for (auto &s : surf)
    ao[s.index] = s.occl / max(.001f, s.sum);
  vector<unsigned char> rgb(640 * 480 * 3);
  float nf = 1.f / (factor * factor);
  for (int y = 0; y < 480; y++)
    for (int x = 0; x < 640; x++) {
      float t = (y + .5f) / 480;
      V bg{sqrtf(232 * 232 * (1 - t) + 188 * 188 * t),
           sqrtf(236 * 236 * (1 - t) + 188 * 188 * t),
           sqrtf(240 * 240 * (1 - t) + 188 * 188 * t)},
          acc{};
      for (int yy = y * factor; yy < (y + 1) * factor; yy++)
        for (int xx = x * factor; xx < (x + 1) * factor; xx++) {
          int i = yy * W + xx;
          if (z[i] < -1e7) {
            acc = acc + bg;
            continue;
          }
          V N = ns[i], n = eye.to(N);
          float soft = 0.f, weight = 0.f;
          bool edge = false;
          for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
              if (xx + dx < 0 || yy + dy < 0 || xx + dx >= W || yy + dy >= H)
                continue;
              int j = i + dy * W + dx;
              float dz = z[i] - z[j];
              if (N.dot(ns[j]) > .965f && abs(dz) < 4) {
                soft += ao[j];
                weight += 1;
              }
              if ((dx == 0 || dy == 0) && (N.dot(ns[j]) < .89f || dz > 3.3f))
                edge = true;
            }
          soft /= max(weight, 1.f);
          float ndl = N.dot(light);
          float bright = 116.f + 83.f * max(0.f, ndl) + 14.f * n.y + 8.f * n.z;
          bright += 6.f * powf(max(0.f, n.z), 5);
          bright *= 1 - .57f * soft;
          if (edge)
            bright = bright * .46f + 10.f;
          acc = acc + V{bright * .979f, bright, bright * 1.025f};
        }
      auto cv = [&](float c) {
        return static_cast<unsigned char>(clamp(int(c * nf + .5f), 0, 255));
      };
      int p = y * 640 + x;
      rgb[3 * p] = cv(acc.x);
      rgb[3 * p + 1] = cv(acc.y);
      rgb[3 * p + 2] = cv(acc.z);
    }
  cout.write(reinterpret_cast<const char *>(rgb.data()), rgb.size());
}

int main(int argc, char **argv) {
  try {
    load();
    for (int i = 1; i < argc; ++i)
      render(stoi(argv[i]));
  } catch (const exception &error) {
    cerr << error.what() << endl;
    return 1;
  }
}
