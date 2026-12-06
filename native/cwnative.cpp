// _cwnative: Christmas Wonderland 눈 물리 C++ 확장 모듈 (CPython C API 직접 사용 - pybind11/numpy 불필요).
//  - SnowCore  : 데스크톱 눈 (snow_core.hpp)
//  - GlobeCore : 스노우볼 눈 (globe_core.hpp)
// 모든 호출은 C++ 예외를 Python 예외(RuntimeError)로 바꿔 넘긴다 -> 프로그램이 비정상 종료되지 않는다.
#define PY_SSIZE_T_CLEAN
#ifndef NOMINMAX
#define NOMINMAX            // Windows 헤더의 min/max 매크로가 std::min/std::max 를 깨지 않게
#endif
#include <Python.h>

#include <cstring>

#include "globe_core.hpp"
#include "snow_core.hpp"

using namespace cw;

#define NATIVE_VERSION "2.1.0"

#define TRY try {
#define CATCH                                                                       \
    }                                                                               \
    catch (const std::exception& e_) { PyErr_SetString(PyExc_RuntimeError, e_.what()); return nullptr; } \
    catch (...) { PyErr_SetString(PyExc_RuntimeError, "native error"); return nullptr; }

// ----------------------------------------------------------------------------- 변환 도우미
static bool to_double(PyObject* o, double& out) {
    out = PyFloat_AsDouble(o);
    return !(out == -1.0 && PyErr_Occurred());
}
static bool seq_to_doubles(PyObject* o, std::vector<double>& out, bool allow_none = false) {
    PyObject* fast = PySequence_Fast(o, "sequence expected");
    if (!fast) return false;
    Py_ssize_t n = PySequence_Fast_GET_SIZE(fast);
    out.clear();
    out.reserve((size_t)n);
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject* it = PySequence_Fast_GET_ITEM(fast, i);
        double v;
        if (allow_none && it == Py_None) v = std::numeric_limits<double>::quiet_NaN();
        else if (!to_double(it, v)) { Py_DECREF(fast); return false; }
        out.push_back(v);
    }
    Py_DECREF(fast);
    return true;
}
static PyObject* bytes_of(const void* p, size_t n) { return PyBytes_FromStringAndSize((const char*)p, (Py_ssize_t)n); }
static PyObject* new_list_doubles(const std::vector<double>& v) {
    PyObject* l = PyList_New((Py_ssize_t)v.size());
    if (!l) return nullptr;
    for (size_t i = 0; i < v.size(); i++) {
        PyObject* f = PyFloat_FromDouble(v[i]);
        if (!f) { Py_DECREF(l); return nullptr; }
        PyList_SET_ITEM(l, (Py_ssize_t)i, f);
    }
    return l;
}

// ============================================================================= SnowCore
struct SnowObj { PyObject_HEAD SnowCore* core; };
static PyTypeObject* SnowType = nullptr;

static PyObject* Snow_new(PyTypeObject* type, PyObject* args, PyObject*) {
    unsigned long long seed = 0;
    if (!PyArg_ParseTuple(args, "K", &seed)) return nullptr;
    SnowObj* self = (SnowObj*)type->tp_alloc(type, 0);
    if (!self) return nullptr;
    try { self->core = new SnowCore((uint64_t)seed); }
    catch (...) { Py_DECREF(self); PyErr_SetString(PyExc_MemoryError, "SnowCore"); return nullptr; }
    return (PyObject*)self;
}
static void Snow_dealloc(PyObject* o) {
    PyTypeObject* tp = Py_TYPE(o);
    delete ((SnowObj*)o)->core;
    tp->tp_free(o);
    Py_DECREF(tp);
}
#define CORE (((SnowObj*)self)->core)

static bool apply_params(SnowCore* c, PyObject* d) {
    if (!PyDict_Check(d)) { PyErr_SetString(PyExc_TypeError, "dict expected"); return false; }
    PyObject *k, *v;
    Py_ssize_t pos = 0;
    while (PyDict_Next(d, &pos, &k, &v)) {
        const char* name = PyUnicode_AsUTF8(k);
        if (!name) return false;
        double x;
        if (!to_double(v, x)) return false;
        double* p = c->param_ptr(name);
        if (!p) { PyErr_SetString(PyExc_AttributeError, name); return false; }
        if (!std::isfinite(x)) { PyErr_SetString(PyExc_ValueError, name); return false; }
        *p = x;
    }
    return true;
}
static PyObject* Snow_set_params(PyObject* self, PyObject* d) {
    TRY if (!apply_params(CORE, d)) return nullptr; Py_RETURN_NONE; CATCH
}
static PyObject* Snow_configure(PyObject* self, PyObject* d) {
    TRY if (!apply_params(CORE, d)) return nullptr; CORE->configure_done(); Py_RETURN_NONE; CATCH
}
static PyObject* Snow_get_param(PyObject* self, PyObject* name) {
    const char* n = PyUnicode_AsUTF8(name);
    if (!n) return nullptr;
    double* p = CORE->param_ptr(n);
    if (!p) { PyErr_SetString(PyExc_AttributeError, n); return nullptr; }
    return PyFloat_FromDouble(*p);
}
static PyObject* Snow_set_bounds(PyObject* self, PyObject* args) {
    double l, t, r, b;
    if (!PyArg_ParseTuple(args, "dddd", &l, &t, &r, &b)) return nullptr;
    TRY CORE->set_bounds(l, t, r, b); Py_RETURN_NONE; CATCH
}
static PyObject* Snow_step(PyObject* self, PyObject* arg) {
    double dt;
    if (!to_double(arg, dt)) return nullptr;
    TRY CORE->step(dt); Py_RETURN_NONE; CATCH
}
static PyObject* Snow_set_cursor(PyObject* self, PyObject* args) {
    PyObject* pos;
    double dt;
    if (!PyArg_ParseTuple(args, "Od", &pos, &dt)) return nullptr;
    TRY
    if (pos == Py_None) CORE->set_cursor(false, 0, 0, dt);
    else {
        std::vector<double> xy;
        if (!seq_to_doubles(pos, xy) || xy.size() < 2) { if (!PyErr_Occurred()) PyErr_SetString(PyExc_ValueError, "pos"); return nullptr; }
        CORE->set_cursor(true, xy[0], xy[1], dt);
    }
    Py_RETURN_NONE;
    CATCH
}
static PyObject* Snow_trigger_gust(PyObject* self, PyObject* args) {
    PyObject *s, *d;
    if (!PyArg_ParseTuple(args, "OO", &s, &d)) return nullptr;
    double sv = 0, dv = 0;
    if (s != Py_None && !to_double(s, sv)) return nullptr;
    if (d != Py_None && !to_double(d, dv)) return nullptr;
    TRY return PyFloat_FromDouble(CORE->trigger_gust(s != Py_None, sv, d != Py_None, dv)); CATCH
}
static PyObject* Snow_pop_gust_events(PyObject* self, PyObject*) {
    TRY
    auto& ev = CORE->gust_events;
    PyObject* l = PyList_New((Py_ssize_t)ev.size());
    if (!l) return nullptr;
    for (size_t i = 0; i < ev.size(); i++) PyList_SET_ITEM(l, (Py_ssize_t)i, Py_BuildValue("(dd)", ev[i].first, ev[i].second));
    ev.clear();
    return l;
    CATCH
}
static PyObject* Snow_set_monitors(PyObject* self, PyObject* args) {
    PyObject *rects, *floors;
    if (!PyArg_ParseTuple(args, "OO", &rects, &floors)) return nullptr;
    std::vector<double> flat, fl;
    PyObject* fast = PySequence_Fast(rects, "rects");
    if (!fast) return nullptr;
    for (Py_ssize_t i = 0; i < PySequence_Fast_GET_SIZE(fast); i++) {
        std::vector<double> r;
        if (!seq_to_doubles(PySequence_Fast_GET_ITEM(fast, i), r) || r.size() < 4) {
            Py_DECREF(fast);
            if (!PyErr_Occurred()) PyErr_SetString(PyExc_ValueError, "rect");
            return nullptr;
        }
        flat.insert(flat.end(), r.begin(), r.begin() + 4);
    }
    Py_DECREF(fast);
    if (floors != Py_None && !seq_to_doubles(floors, fl, true)) return nullptr;
    TRY CORE->set_monitors(flat, fl); Py_RETURN_NONE; CATCH
}
static PyObject* Snow_set_floors(PyObject* self, PyObject* floors) {
    std::vector<double> fl;
    if (!seq_to_doubles(floors, fl, true)) return nullptr;
    TRY return PyBool_FromLong(CORE->set_floors(fl)); CATCH
}
static PyObject* Snow_floor_at(PyObject* self, PyObject* arg) {
    double x;
    if (!to_double(arg, x)) return nullptr;
    return PyFloat_FromDouble(CORE->floor_at(x));
}
static PyObject* Snow_set_surfaces(PyObject* self, PyObject* lst) {
    PyObject* fast = PySequence_Fast(lst, "surfaces");
    if (!fast) return nullptr;
    std::vector<SurfIn> in;
    for (Py_ssize_t i = 0; i < PySequence_Fast_GET_SIZE(fast); i++) {
        PyObject* it = PySequence_Fast_GET_ITEM(fast, i);
        int id;
        double l, t, r;
        PyObject* segs;
        if (!PyArg_ParseTuple(it, "idddO", &id, &l, &t, &r, &segs)) { Py_DECREF(fast); return nullptr; }
        std::vector<double> sv;
        if (!seq_to_doubles(segs, sv)) { Py_DECREF(fast); return nullptr; }
        SurfIn s{id, l, t, r, {}};
        for (size_t q = 0; q + 1 < sv.size(); q += 2) s.segs.emplace_back(sv[q], sv[q + 1]);
        in.push_back(std::move(s));
    }
    Py_DECREF(fast);
    TRY CORE->set_surfaces(in); Py_RETURN_NONE; CATCH
}
static PyObject* Snow_reset(PyObject* self, PyObject*) { TRY CORE->reset(); Py_RETURN_NONE; CATCH }
static PyObject* Snow_clear_piles(PyObject* self, PyObject*) { TRY CORE->clear_piles(); Py_RETURN_NONE; CATCH }

static PyObject* Snow_take_snow(PyObject* self, PyObject* args) {
    int id, c0, c1;
    double frac, min_h;
    if (!PyArg_ParseTuple(args, "iiidd", &id, &c0, &c1, &frac, &min_h)) return nullptr;
    TRY
    Pile* p = CORE->find_pile(id);
    if (!p) return PyFloat_FromDouble(0.0);
    return PyFloat_FromDouble(CORE->take_snow(*p, c0, c1, frac, min_h));
    CATCH
}
static PyObject* Snow_push_snow(PyObject* self, PyObject* args) {
    int id, c;
    double amount;
    if (!PyArg_ParseTuple(args, "iid", &id, &c, &amount)) return nullptr;
    TRY
    Pile* p = CORE->find_pile(id);
    if (p) CORE->push_snow(*p, c, amount);
    Py_RETURN_NONE;
    CATCH
}
static PyObject* Snow_spawn_external(PyObject* self, PyObject* a) { double m; if (!to_double(a, m)) return nullptr; CORE->spawn_external(m); Py_RETURN_NONE; }
static PyObject* Snow_discard_external(PyObject* self, PyObject* a) { double m; if (!to_double(a, m)) return nullptr; CORE->discard_external(m); Py_RETURN_NONE; }
static PyObject* Snow_melt_external(PyObject* self, PyObject* a) { double m; if (!to_double(a, m)) return nullptr; CORE->melt_external(m); Py_RETURN_NONE; }
static PyObject* Snow_ledger(PyObject* self, PyObject*) {
    return Py_BuildValue("(dddd)", CORE->mass_added, CORE->mass_melted, CORE->mass_lost, CORE->mass_ext);
}
static PyObject* Snow_set_ledger(PyObject* self, PyObject* args) {
    double a, m, l, e;
    if (!PyArg_ParseTuple(args, "dddd", &a, &m, &l, &e)) return nullptr;
    CORE->mass_added = a; CORE->mass_melted = m; CORE->mass_lost = l; CORE->mass_ext = e;
    Py_RETURN_NONE;
}
static PyObject* Snow_melt_rate(PyObject* self, PyObject*) { return PyFloat_FromDouble(CORE->melt_rate()); }
static PyObject* Snow_max_cells(PyObject* self, PyObject*) { return PyFloat_FromDouble(CORE->max_cells()); }
static PyObject* Snow_target_count(PyObject* self, PyObject*) { return PyLong_FromLong(CORE->target_count()); }
static PyObject* Snow_wind_vector(PyObject* self, PyObject*) {
    double x, y;
    CORE->wind_vector(x, y);
    return Py_BuildValue("(dd)", x, y);
}
static PyObject* Snow_total_mass(PyObject* self, PyObject*) { return PyFloat_FromDouble(CORE->total_mass()); }
static PyObject* Snow_mass_balance(PyObject* self, PyObject*) { return PyFloat_FromDouble(CORE->mass_balance()); }
static PyObject* Snow_eff_wind(PyObject* self, PyObject*) {
    return PyFloat_FromDouble(CORE->eff_set ? CORE->eff_wind : CORE->P.wind_strength);
}
static PyObject* Snow_version(PyObject* self, PyObject*) { return PyLong_FromLongLong(CORE->version); }
static PyObject* Snow_struct_version(PyObject* self, PyObject*) { return PyLong_FromLongLong(CORE->struct_version); }

// 눈송이를 한 번에 넘긴다: (x[n] y[n] angle[n] 이 이어진 double 바이트, tier 바이트, alpha 바이트, n)
static PyObject* Snow_render_flakes(PyObject* self, PyObject*) {
    TRY
    const auto& fl = CORE->flakes;
    size_t n = fl.size();
    std::vector<double> d(n * 3);
    std::vector<unsigned char> tier(n), alpha(n);
    for (size_t i = 0; i < n; i++) {
        d[i] = fl[i].x; d[n + i] = fl[i].y; d[2 * n + i] = fl[i].angle;
        tier[i] = (unsigned char)fl[i].tier; alpha[i] = (unsigned char)fl[i].alpha;
    }
    PyObject *a = bytes_of(d.data(), d.size() * sizeof(double)), *b = bytes_of(tier.data(), n), *c = bytes_of(alpha.data(), n);
    if (!a || !b || !c) { Py_XDECREF(a); Py_XDECREF(b); Py_XDECREF(c); return nullptr; }
    PyObject* r = Py_BuildValue("(NNNn)", a, b, c, (Py_ssize_t)n);
    return r;
    CATCH
}
static PyObject* Snow_render_parcels(PyObject* self, PyObject*) {
    TRY
    const auto& pc = CORE->parcels;
    size_t n = pc.size();
    std::vector<double> d(n * 3);
    for (size_t i = 0; i < n; i++) { d[i] = pc[i]->x; d[n + i] = pc[i]->y; d[2 * n + i] = pc[i]->carry; }
    PyObject* a = bytes_of(d.data(), d.size() * sizeof(double));
    if (!a) return nullptr;
    return Py_BuildValue("(Nn)", a, (Py_ssize_t)n);
    CATCH
}
static PyObject* Snow_counts(PyObject* self, PyObject*) {
    return Py_BuildValue("(nnnn)", (Py_ssize_t)CORE->flakes.size(), (Py_ssize_t)CORE->parcels.size(),
                         (Py_ssize_t)CORE->reservoir.size(), (Py_ssize_t)CORE->piles.size());
}
static PyObject* Snow_pile_ids(PyObject* self, PyObject*) {
    TRY
    PyObject* l = PyList_New((Py_ssize_t)CORE->piles.size());
    if (!l) return nullptr;
    for (size_t i = 0; i < CORE->piles.size(); i++) PyList_SET_ITEM(l, (Py_ssize_t)i, PyLong_FromLong(CORE->piles[i]->id));
    return l;
    CATCH
}
static PyObject* Snow_pile_info(PyObject* self, PyObject* arg) {
    long id = PyLong_AsLong(arg);
    if (id == -1 && PyErr_Occurred()) return nullptr;
    TRY
    Pile* p = CORE->find_pile((int)id);
    if (!p) Py_RETURN_NONE;
    PyObject* segs = PyList_New((Py_ssize_t)p->segments.size());
    if (!segs) return nullptr;
    for (size_t i = 0; i < p->segments.size(); i++)
        PyList_SET_ITEM(segs, (Py_ssize_t)i, Py_BuildValue("(dd)", p->segments[i].first, p->segments[i].second));
    return Py_BuildValue("(dddONndddi)", p->left, p->top, p->cell, p->closed ? Py_True : Py_False, segs,
                         (Py_ssize_t)p->cells.size(), p->wvx, p->wvy, p->maxh, p->miss);
    CATCH
}
static PyObject* Snow_pile_cells(PyObject* self, PyObject* arg) {
    long id = PyLong_AsLong(arg);
    if (id == -1 && PyErr_Occurred()) return nullptr;
    TRY
    Pile* p = CORE->find_pile((int)id);
    if (!p) return PyList_New(0);
    return new_list_doubles(p->cells);
    CATCH
}
static PyObject* Snow_pile_set_cells(PyObject* self, PyObject* args) {
    int id;
    PyObject* seq;
    if (!PyArg_ParseTuple(args, "iO", &id, &seq)) return nullptr;
    std::vector<double> v;
    if (!seq_to_doubles(seq, v)) return nullptr;
    TRY
    Pile* p = CORE->find_pile(id);
    if (p) { p->cells = std::move(v); ++CORE->version; }
    Py_RETURN_NONE;
    CATCH
}
static PyObject* Snow_visible_at(PyObject* self, PyObject* args) {
    int id;
    double x;
    if (!PyArg_ParseTuple(args, "id", &id, &x)) return nullptr;
    Pile* p = CORE->find_pile(id);
    return PyBool_FromLong(p ? p->visible_at(x) : 0);
}
static PyObject* Snow_perf(PyObject* self, PyObject*) {
    const double* p = CORE->perf;
    return Py_BuildValue("(ddddd)", p[0], p[1], p[2], p[3], p[4]);
}
static PyObject* Snow_pstat(PyObject* self, PyObject*) {
    const double* p = CORE->pstat;
    return Py_BuildValue("(ddddddddd)", p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8]);
}

static PyMethodDef Snow_methods[] = {
    {"set_params", Snow_set_params, METH_O, nullptr},
    {"configure", Snow_configure, METH_O, nullptr},
    {"get_param", Snow_get_param, METH_O, nullptr},
    {"set_bounds", Snow_set_bounds, METH_VARARGS, nullptr},
    {"step", Snow_step, METH_O, nullptr},
    {"set_cursor", Snow_set_cursor, METH_VARARGS, nullptr},
    {"trigger_gust", Snow_trigger_gust, METH_VARARGS, nullptr},
    {"pop_gust_events", Snow_pop_gust_events, METH_NOARGS, nullptr},
    {"set_monitors", Snow_set_monitors, METH_VARARGS, nullptr},
    {"set_floors", Snow_set_floors, METH_O, nullptr},
    {"floor_at", Snow_floor_at, METH_O, nullptr},
    {"set_surfaces", Snow_set_surfaces, METH_O, nullptr},
    {"reset", Snow_reset, METH_NOARGS, nullptr},
    {"clear_piles", Snow_clear_piles, METH_NOARGS, nullptr},
    {"take_snow", Snow_take_snow, METH_VARARGS, nullptr},
    {"push_snow", Snow_push_snow, METH_VARARGS, nullptr},
    {"spawn_external", Snow_spawn_external, METH_O, nullptr},
    {"discard_external", Snow_discard_external, METH_O, nullptr},
    {"melt_external", Snow_melt_external, METH_O, nullptr},
    {"ledger", Snow_ledger, METH_NOARGS, nullptr},
    {"set_ledger", Snow_set_ledger, METH_VARARGS, nullptr},
    {"melt_rate", Snow_melt_rate, METH_NOARGS, nullptr},
    {"max_cells", Snow_max_cells, METH_NOARGS, nullptr},
    {"target_count", Snow_target_count, METH_NOARGS, nullptr},
    {"wind_vector", Snow_wind_vector, METH_NOARGS, nullptr},
    {"total_mass", Snow_total_mass, METH_NOARGS, nullptr},
    {"mass_balance", Snow_mass_balance, METH_NOARGS, nullptr},
    {"eff_wind", Snow_eff_wind, METH_NOARGS, nullptr},
    {"version", Snow_version, METH_NOARGS, nullptr},
    {"struct_version", Snow_struct_version, METH_NOARGS, nullptr},
    {"render_flakes", Snow_render_flakes, METH_NOARGS, nullptr},
    {"render_parcels", Snow_render_parcels, METH_NOARGS, nullptr},
    {"counts", Snow_counts, METH_NOARGS, nullptr},
    {"pile_ids", Snow_pile_ids, METH_NOARGS, nullptr},
    {"pile_info", Snow_pile_info, METH_O, nullptr},
    {"pile_cells", Snow_pile_cells, METH_O, nullptr},
    {"pile_set_cells", Snow_pile_set_cells, METH_VARARGS, nullptr},
    {"visible_at", Snow_visible_at, METH_VARARGS, nullptr},
    {"perf", Snow_perf, METH_NOARGS, nullptr},
    {"pstat", Snow_pstat, METH_NOARGS, nullptr},
    {nullptr, nullptr, 0, nullptr}};

// ============================================================================= GlobeCore
struct GlobeObj { PyObject_HEAD GlobeCore* core; };
static PyTypeObject* GlobeType = nullptr;

static PyObject* Globe_new(PyTypeObject* type, PyObject* args, PyObject*) {
    unsigned long long seed;
    int gw;
    double gx, gy, grx, gry, scx, scy, wr;
    if (!PyArg_ParseTuple(args, "Kiddddddd", &seed, &gw, &gx, &gy, &grx, &gry, &scx, &scy, &wr)) return nullptr;
    GlobeObj* self = (GlobeObj*)type->tp_alloc(type, 0);
    if (!self) return nullptr;
    try { self->core = new GlobeCore((uint64_t)seed, gw, gx, gy, grx, gry, scx, scy, wr); }
    catch (...) { Py_DECREF(self); PyErr_SetString(PyExc_MemoryError, "GlobeCore"); return nullptr; }
    return (PyObject*)self;
}
static void Globe_dealloc(PyObject* o) {
    PyTypeObject* tp = Py_TYPE(o);
    delete ((GlobeObj*)o)->core;
    tp->tp_free(o);
    Py_DECREF(tp);
}
#define GCORE (((GlobeObj*)self)->core)

static PyObject* Globe_configure(PyObject* self, PyObject* args) {
    double size, speed;
    int tn, tb, ts, initial;
    if (!PyArg_ParseTuple(args, "ddiiip", &size, &speed, &tn, &tb, &ts, &initial)) return nullptr;
    int target[3] = {tn, tb, ts};
    TRY GCORE->configure(size, speed, target, initial != 0); Py_RETURN_NONE; CATCH
}
static PyObject* Globe_set_obstacles(PyObject* self, PyObject* lst) {
    PyObject* fast = PySequence_Fast(lst, "obstacles");
    if (!fast) return nullptr;
    std::vector<GObstacle> obs;
    for (Py_ssize_t i = 0; i < PySequence_Fast_GET_SIZE(fast); i++) {
        PyObject* it = PySequence_Fast_GET_ITEM(fast, i);
        GObstacle ob;
        PyObject* prof;
        if (!PyArg_ParseTuple(it, "ddddddddO", &ob.x0, &ob.x1, &ob.cx, &ob.ay, &ob.depth, &ob.top, &ob.hh, &ob.hw, &prof)) {
            Py_DECREF(fast);
            return nullptr;
        }
        if (prof != Py_None) {
            std::vector<double> pv;
            if (!seq_to_doubles(prof, pv)) { Py_DECREF(fast); return nullptr; }
            ob.has_profile = true;
            for (size_t q = 0; q + 1 < pv.size(); q += 2) { ob.pu.push_back(pv[q]); ob.pv.push_back(pv[q + 1]); }
        }
        {
            double w = ob.x1 - ob.x0;
            if (!std::isfinite(w) || w < -1.0e6 || w > 1.0e6 || !std::isfinite(ob.cx) || !std::isfinite(ob.ay) ||
                !std::isfinite(ob.depth) || !std::isfinite(ob.top) || !std::isfinite(ob.hh) || !std::isfinite(ob.hw) ||
                !std::isfinite(ob.x0)) {
                Py_DECREF(fast);
                PyErr_SetString(PyExc_ValueError, "obstacle");
                return nullptr;
            }
            int nc = toi(w) + 2;
            ob.cols.assign((size_t)(nc < 1 ? 1 : nc), 0.0);
        }
        obs.push_back(std::move(ob));
    }
    Py_DECREF(fast);
    TRY GCORE->set_obstacles(std::move(obs)); Py_RETURN_NONE; CATCH
}
static PyObject* Globe_auto_shake(PyObject* self, PyObject*) { TRY return PyBool_FromLong(GCORE->auto_shake()); CATCH }
static PyObject* Globe_step(PyObject* self, PyObject* args) {
    double dt, ax, ay;
    if (!PyArg_ParseTuple(args, "ddd", &dt, &ax, &ay)) return nullptr;
    TRY GCORE->step(dt, ax, ay); Py_RETURN_NONE; CATCH
}
static PyObject* Globe_idle(PyObject* self, PyObject*) { return PyBool_FromLong(GCORE->idle()); }
static PyObject* Globe_set_shake_strength(PyObject* self, PyObject* a) {
    double v;
    if (!to_double(a, v)) return nullptr;
    GCORE->shake_strength = v;
    Py_RETURN_NONE;
}
static PyObject* Globe_state(PyObject* self, PyObject*) {
    GlobeCore* c = GCORE;
    return Py_BuildValue("(dddidd)", c->air_x, c->air_y, c->energy, c->rest_count, c->auto_t, c->cool);
}
static PyObject* Globe_set_state(PyObject* self, PyObject* args) {
    double ax, ay, en;
    if (!PyArg_ParseTuple(args, "ddd", &ax, &ay, &en)) return nullptr;
    GCORE->air_x = ax; GCORE->air_y = ay; GCORE->energy = en;
    Py_RETURN_NONE;
}
static PyObject* Globe_version(PyObject* self, PyObject*) { return PyLong_FromLongLong(GCORE->version); }
static PyObject* Globe_snapshot(PyObject* self, PyObject*) {
    TRY
    const auto& fl = GCORE->flakes;
    size_t n = fl.size();
    std::vector<double> d(n * 4);
    std::vector<unsigned char> kind(n), rest(n);
    for (size_t i = 0; i < n; i++) {
        d[i] = fl[i].x; d[n + i] = fl[i].y; d[2 * n + i] = fl[i].ph; d[3 * n + i] = GCORE->depth_of(fl[i]);
        kind[i] = (unsigned char)fl[i].kind; rest[i] = fl[i].rest ? 1 : 0;
    }
    PyObject *a = bytes_of(d.data(), d.size() * sizeof(double)), *b = bytes_of(kind.data(), n), *c = bytes_of(rest.data(), n);
    if (!a || !b || !c) { Py_XDECREF(a); Py_XDECREF(b); Py_XDECREF(c); return nullptr; }
    return Py_BuildValue("(NNNn)", a, b, c, (Py_ssize_t)n);
    CATCH
}
static PyObject* Globe_counts(PyObject* self, PyObject*) {
    int c[3] = {0, 0, 0};
    for (const auto& f : GCORE->flakes) c[f.kind]++;
    return Py_BuildValue("(iiiin)", c[0], c[1], c[2], GCORE->rest_count, (Py_ssize_t)GCORE->flakes.size());
}
static PyObject* Globe_piles(PyObject* self, PyObject*) {     // 테스트/진단: 바닥 쌓임 배열
    TRY
    PyObject* l = PyList_New(globe::PILE_BINS);
    for (int i = 0; i < globe::PILE_BINS; i++) PyList_SET_ITEM(l, i, new_list_doubles(GCORE->pile[i]));
    return l;
    CATCH
}
static PyObject* Globe_raw(PyObject* self, PyObject*) {         // 테스트: 눈송이 전체 상태 (x,y,vx,vy,kind,lane,ph,rest,surf,col)
    TRY
    const auto& fl = GCORE->flakes;
    PyObject* l = PyList_New((Py_ssize_t)fl.size());
    for (size_t i = 0; i < fl.size(); i++) {
        const GFlake& f = fl[i];
        PyList_SET_ITEM(l, (Py_ssize_t)i, Py_BuildValue("(ddddiddiii)", f.x, f.y, f.vx, f.vy, f.kind, f.lane, f.ph, f.rest ? 1 : 0, f.surf, f.col));
    }
    return l;
    CATCH
}

static PyMethodDef Globe_methods[] = {
    {"configure", Globe_configure, METH_VARARGS, nullptr},
    {"set_obstacles", Globe_set_obstacles, METH_O, nullptr},
    {"auto_shake", Globe_auto_shake, METH_NOARGS, nullptr},
    {"step", Globe_step, METH_VARARGS, nullptr},
    {"idle", Globe_idle, METH_NOARGS, nullptr},
    {"set_shake_strength", Globe_set_shake_strength, METH_O, nullptr},
    {"state", Globe_state, METH_NOARGS, nullptr},
    {"set_state", Globe_set_state, METH_VARARGS, nullptr},
    {"version", Globe_version, METH_NOARGS, nullptr},
    {"snapshot", Globe_snapshot, METH_NOARGS, nullptr},
    {"counts", Globe_counts, METH_NOARGS, nullptr},
    {"piles", Globe_piles, METH_NOARGS, nullptr},
    {"raw", Globe_raw, METH_NOARGS, nullptr},
    {nullptr, nullptr, 0, nullptr}};

// ============================================================================= 모듈 함수 (테스트/검증용)
static PyObject* mod_rng_sample(PyObject*, PyObject* args) {
    unsigned long long seed;
    const char* kind;
    int n;
    if (!PyArg_ParseTuple(args, "Ksi", &seed, &kind, &n)) return nullptr;
    PyRandom r((uint64_t)seed);
    PyObject* l = PyList_New(n);
    for (int i = 0; i < n; i++) {
        PyObject* v;
        if (!strcmp(kind, "random")) v = PyFloat_FromDouble(r.random());
        else if (!strcmp(kind, "uniform")) v = PyFloat_FromDouble(r.uniform(-3.5, 7.25));
        else if (!strcmp(kind, "randint")) v = PyLong_FromLong(r.randint(1, 6));
        else if (!strcmp(kind, "randrange")) v = PyLong_FromLong(r.randrange(7));
        else if (!strcmp(kind, "randrange1")) v = PyLong_FromLong(r.randrange(1));
        else if (!strcmp(kind, "expo")) v = PyFloat_FromDouble(r.expovariate(0.3));
        else { Py_DECREF(l); PyErr_SetString(PyExc_ValueError, kind); return nullptr; }
        PyList_SET_ITEM(l, i, v);
    }
    return l;
}
static PyObject* mod_pile_phase(PyObject*, PyObject* args) {
    double l, t;
    if (!PyArg_ParseTuple(args, "dd", &l, &t)) return nullptr;
    return PyFloat_FromDouble(pile_phase(l, t));
}
static PyObject* mod_fdiv(PyObject*, PyObject* args) {
    double a, b;
    if (!PyArg_ParseTuple(args, "dd", &a, &b)) return nullptr;
    return Py_BuildValue("(dd)", floordiv(a, b), pymod(a, b));
}
static PyObject* mod_globe_constants(PyObject*, PyObject*) {
    PyObject* l = PyList_New(0);
    for (int k = 0; k < 3; k++)
        for (int j = 0; j < 7; j++) { PyObject* f = PyFloat_FromDouble(globe::PARAMS[k][j]); PyList_Append(l, f); Py_DECREF(f); }
    const double rest[] = {globe::ACC_MAX, globe::RELEASE_ACC, globe::ENERGY_TAU, globe::ENERGY_REF, globe::AIR_TAU, globe::AIR_COUPLE,
                           globe::AIR_MAX, globe::PILE_K, globe::PILE_MAX, globe::AUTO_DUR, globe::AUTO_ACC, globe::AUTO_COOLDOWN,
                           globe::FLAKE_COLLIDE_ENERGY, (double)globe::PILE_BINS};
    for (double v : rest) { PyObject* f = PyFloat_FromDouble(v); PyList_Append(l, f); Py_DECREF(f); }
    return l;
}
static PyObject* mod_snow_constants(PyObject*, PyObject*) {
    // 원본 snow/physics.py, matter.py, melt.py 상수와 대조하기 위한 값 (core/native 가 시작 시 비교한다)
    PyObject* d = PyDict_New();
    auto put = [&](const char* k, double v) { PyObject* f = PyFloat_FromDouble(v); PyDict_SetItemString(d, k, f); Py_DECREF(f); };
    put("BUCKET", BUCKET); put("EDGE_CAP", EDGE_CAP); put("GRAVITY", GRAVITY); put("SLOPE", SLOPE);
    put("MERGE_MAX", MERGE_MAX); put("WIND_MAX_PX", WIND_MAX_PX); put("TEMP_GRAVITY", TEMP_GRAVITY);
    put("TEMP_DRAG", TEMP_DRAG); put("TEMP_MAX", TEMP_MAX); put("TEMP_GRACE", TEMP_GRACE); put("MELT_TICK", MELT_TICK);
    put("RESERVOIR_BIN", RESERVOIR_BIN); put("RESERVOIR_MAX", (double)RESERVOIR_MAX); put("FLUSH_BUDGET", FLUSH_BUDGET);
    put("MAX_PARCELS", (double)MAX_PARCELS); put("MISS_GRACE", MISS_GRACE); put("REF_AREA", REF_AREA);
    put("V140_CAP_BASE", V140_CAP_BASE); put("V140_CAP_SPAN", V140_CAP_SPAN); put("CAP_SCALE", CAP_SCALE);
    PyObject* w = PyList_New(0);
    for (double v : TIER_WEIGHTS) { PyObject* f = PyFloat_FromDouble(v); PyList_Append(w, f); Py_DECREF(f); }
    PyDict_SetItemString(d, "TIER_WEIGHTS", w); Py_DECREF(w);
    PyObject* tp = PyList_New(0);
    for (int i = 1; i <= 4; i++) {
        const double row[5] = {TIER_PARAMS[i].lo, TIER_PARAMS[i].hi, TIER_PARAMS[i].drag, TIER_PARAMS[i].amount, (double)TIER_PARAMS[i].cols};
        for (double v : row) { PyObject* f = PyFloat_FromDouble(v); PyList_Append(tp, f); Py_DECREF(f); }
    }
    PyDict_SetItemString(d, "TIER_PARAMS", tp); Py_DECREF(tp);
    return d;
}

static PyMethodDef mod_methods[] = {
    {"rng_sample", mod_rng_sample, METH_VARARGS, nullptr},
    {"pile_phase", mod_pile_phase, METH_VARARGS, nullptr},
    {"fdiv", mod_fdiv, METH_VARARGS, nullptr},
    {"globe_constants", mod_globe_constants, METH_NOARGS, nullptr},
    {"snow_constants", mod_snow_constants, METH_NOARGS, nullptr},
    {nullptr, nullptr, 0, nullptr}};

static struct PyModuleDef moddef = {PyModuleDef_HEAD_INIT, "_cwnative", "Christmas Wonderland native snow physics", -1, mod_methods,
                                    nullptr, nullptr, nullptr, nullptr};

PyMODINIT_FUNC PyInit__cwnative(void) {
    PyObject* m = PyModule_Create(&moddef);
    if (!m) return nullptr;
    PyType_Slot snow_slots[] = {{Py_tp_new, (void*)Snow_new}, {Py_tp_dealloc, (void*)Snow_dealloc},
                                {Py_tp_methods, (void*)Snow_methods}, {0, nullptr}};
    PyType_Spec snow_spec = {"_cwnative.SnowCore", sizeof(SnowObj), 0, Py_TPFLAGS_DEFAULT, snow_slots};
    PyType_Slot globe_slots[] = {{Py_tp_new, (void*)Globe_new}, {Py_tp_dealloc, (void*)Globe_dealloc},
                                 {Py_tp_methods, (void*)Globe_methods}, {0, nullptr}};
    PyType_Spec globe_spec = {"_cwnative.GlobeCore", sizeof(GlobeObj), 0, Py_TPFLAGS_DEFAULT, globe_slots};
    SnowType = (PyTypeObject*)PyType_FromSpec(&snow_spec);
    GlobeType = (PyTypeObject*)PyType_FromSpec(&globe_spec);
    if (!SnowType || !GlobeType) { Py_DECREF(m); return nullptr; }
    Py_INCREF(SnowType);
    Py_INCREF(GlobeType);
    PyModule_AddObject(m, "SnowCore", (PyObject*)SnowType);
    PyModule_AddObject(m, "GlobeCore", (PyObject*)GlobeType);
    PyModule_AddStringConstant(m, "__version__", NATIVE_VERSION);
    return m;
}
