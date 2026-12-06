#include "wifi_trend.h"
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <string.h>

typedef struct { const char *k, *v; size_t kn, vn; bool string; } Field;
static const char *space(const char *p) { while (isspace((unsigned char)*p)) ++p; return p; }
static const char *quoted_end(const char *p) {
    while (*p && *p != '"') {
        if ((unsigned char)*p < 32) return NULL;
        if (*p == '\\') { ++p; if (!*p) return NULL; }
        ++p;
    }
    return *p == '"' ? p : NULL;
}
static bool eq(const char *p, size_t n, const char *s) { return strlen(s) == n && !memcmp(p, s, n); }
static int fields(const char *p, Field *f, unsigned cap) {
    p = space(p); if (*p++ != '{') return -1;
    unsigned n = 0; p = space(p);
    if (*p == '}') return *space(p + 1) ? -1 : 0;
    for (;;) {
        if (n == cap || *p++ != '"') return -1;
        f[n].k = p; const char *end = quoted_end(p); if (!end) return -1;
        f[n].kn = (size_t)(end - p);
        for (unsigned i = 0; i < n; ++i)
            if (f[i].kn == f[n].kn && !memcmp(f[i].k, p, f[n].kn)) return -1;
        p = space(end + 1); if (*p++ != ':') return -1; p = space(p);
        f[n].string = *p == '"';
        if (f[n].string) {
            f[n].v = ++p; end = quoted_end(p); if (!end) return -1;
            f[n].vn = (size_t)(end - p); p = end + 1;
        } else {
            f[n].v = p;
            while (*p && *p != ',' && *p != '}' && !isspace((unsigned char)*p)) ++p;
            f[n].vn = (size_t)(p - f[n].v); if (!f[n].vn) return -1;
        }
        ++n; p = space(p);
        if (*p == '}') return *space(p + 1) ? -1 : (int)n;
        if (*p++ != ',') return -1;
        p = space(p);
    }
}
static const Field *find(const Field *f, int n, const char *k) {
    for (int i = 0; i < n; ++i) if (eq(f[i].k, f[i].kn, k)) return f + i;
    return NULL;
}
static bool uint_field(const Field *f, uint32_t *out) {
    if (!f || f->string || !f->vn || (f->vn > 1 && f->v[0] == '0')) return false;
    uint32_t v = 0;
    for (size_t i = 0; i < f->vn; ++i) {
        const unsigned d = (unsigned char)f->v[i] - '0';
        if (d > 9 || v > (UINT32_MAX - d) / 10u) return false;
        v = v * 10u + d;
    }
    *out = v; return true;
}
int wifi_parse_report(const char *line, uint8_t grant, WifiReport *r) {
    Field f[24]; const int n = fields(line, f, 24); if (n < 0) return -1;
    const Field *kind = find(f, n, "kind");
    if (!kind || !kind->string) return -1;
    if (!eq(kind->v, kind->vn, "rf_done")) return 0;
    uint32_t id;
    if (!uint_field(find(f, n, "grant"), &id) || id != grant) return -1;
    const Field *ok = find(f, n, "ok"); if (!ok || ok->string) return -1;
    const bool yes = eq(ok->v, ok->vn, "true"), no = eq(ok->v, ok->vn, "false");
    if (!yes && !no) return -1;
    uint32_t count = 0, data = 0, dropped = 0;
    if (yes && (!uint_field(find(f,n,"count"), &count) ||
                !uint_field(find(f,n,"data"), &data) ||
                !uint_field(find(f,n,"dropped"), &dropped) || data > count)) return -1;
    r->grant = grant; r->valid = yes;
    r->count = count; r->data = data; r->dropped = dropped;
    return 1;
}
int wifi_parse_ap(const char *line, uint8_t grant, ApSnapshot *ap) {
    Field f[24]; const int n=fields(line,f,24); if(n<0)return -1;
    const Field *kind=find(f,n,"kind"); if(!kind || !kind->string)return -1;
    if(!eq(kind->v,kind->vn,"ap"))return 0;
    uint32_t id,slot,count,data,ba,air;
    const Field *learned=find(f,n,"learned"),*alias=find(f,n,"alias");
    if(!uint_field(find(f,n,"grant"),&id) || id!=grant ||
       !uint_field(find(f,n,"slot"),&slot) || slot<1 || slot>2 ||
       !uint_field(find(f,n,"count"),&count) || !uint_field(find(f,n,"data"),&data) || data>count ||
       !uint_field(find(f,n,"ba"),&ba) || ba>count ||
       !uint_field(find(f,n,"air_us"),&air) || !learned || learned->string ||
       !alias || !alias->string || alias->vn!=8)return -1;
    const bool yes=eq(learned->v,learned->vn,"true"),no=eq(learned->v,learned->vn,"false");
    if(!yes && !no)return -1;
    uint32_t address=0;
    for(unsigned i=0;i<8;++i){
        unsigned c=(unsigned char)alias->v[i],d;
        if(c>='0' && c<='9')d=c-'0';
        else if(c>='a' && c<='f')d=c-'a'+10;
        else if(c>='A' && c<='F')d=c-'A'+10;
        else return -1;
        address=(address<<4)|d;
    }
    ap->present=true;ap->learned=yes;ap->slot=(uint8_t)slot;ap->alias=address;
    ap->count=count;ap->data=data;ap->ba=ba;ap->duration_sum_us=air;return 1;
}
void wifi_trend_reset(WifiTrend *t, uint32_t exam_id) {
    memset(t, 0, sizeof *t); t->exam_id = exam_id;
}
static void periodicity(const WifiTrend *t, TrendResult *out) {
    const unsigned n = t->history_n; if (n < 64) return;
    double x[TREND_HISTORY]; uint32_t time[TREND_HISTORY];
    const unsigned first = (t->history_head + TREND_HISTORY - n) % TREND_HISTORY;
    for (unsigned i = 0; i < n; ++i) {
        const unsigned k = (first + i) % TREND_HISTORY;
        x[i] = t->history[k]; time[i] = t->times[k];
        /* Receipt-time approximation only. Reject irregular/missing samples. */
        if (i) { const uint32_t d = time[i] - time[i-1];
            if (d < WIFI_POLL_MS - 50u || d > WIFI_POLL_MS + 50u) return;
        }
    }
    double best = 0; unsigned best_lag = 0;
    for (unsigned lag = 2; lag <= n / 3 && lag <= 32; ++lag) {
        double a=0,b=0,aa=0,bb=0,ab=0; const unsigned pairs=n-lag;
        for (unsigned i=lag;i<n;++i) {
            const double u=x[i],v=x[i-lag]; a+=u;b+=v;aa+=u*u;bb+=v*v;ab+=u*v;
        }
        const double va=aa-a*a/pairs,vb=bb-b*b/pairs;
        if (va < 1e-9 || vb < 1e-9) continue;
        const double c=(ab-a*b/pairs)/sqrt(va*vb);
        if (c > best + 1e-6) { best=c; best_lag=lag; }
    }
    if (best >= 0.65) {
        out->period_valid=true; out->correlation=best;
        out->period_ms=best_lag*((double)(time[n-1]-time[0])/(n-1));
    }
}
TrendResult wifi_trend_add(WifiTrend *t, const WifiReport *r) {
    TrendResult out = {0};
    ++t->reports; const unsigned minute=r->elapsed_ms/60000u;
    MinuteStats *m = minute < TREND_MINUTES ? &t->minutes[minute] : NULL;
    if (m) ++m->reports;
    if (!r->valid) { ++t->invalid_reports; t->high_run=0; t->history_n=0; return out; }
    ++t->valid_reports;
    if (m) {
        if (!m->valid_reports || r->count < m->min_count) m->min_count=r->count;
        if (!m->valid_reports || r->count > m->max_count) m->max_count=r->count;
        ++m->valid_reports;
        /* Sums of snapshots: NOT unique frames over the exam (windows may overlap/gap). */
        m->snapshot_count_sum+=r->count; m->snapshot_data_sum+=r->data;
        m->reported_dropped_sum+=r->dropped;
        m->snapshot_ba_sum+=r->ba; m->snapshot_duration_sum_us+=r->duration_sum_us;
    }
    if (t->baseline_n < BASELINE_SAMPLES) {
        ++t->baseline_n; const double d=r->count-t->baseline_mean;
        t->baseline_mean+=d/t->baseline_n; t->baseline_m2+=d*(r->count-t->baseline_mean);
        t->high_run=0;
    } else {
        const double variance=t->baseline_m2/(t->baseline_n-1);
        const double sigma=sqrt(variance > 0 ? variance : 0);
        const double d=r->count-t->baseline_mean;
        if (d > ALERT_MIN_INCREASE && d > ALERT_SIGMA*sigma) ++t->high_run;
        else t->high_run=0;
        out.unusual_activity=t->high_run>=ALERT_CONSECUTIVE;
    }
    out.baseline=t->baseline_mean; out.delta=r->count-t->baseline_mean;
    out.baseline_ready=t->baseline_n>=BASELINE_SAMPLES;
    t->history[t->history_head]=r->count; t->times[t->history_head]=r->elapsed_ms;
    t->history_head=(t->history_head+1)%TREND_HISTORY;
    if (t->history_n<TREND_HISTORY) ++t->history_n;
    t->last_valid_ms=r->elapsed_ms;
    /* Run the more expensive correlation only every 16 valid reports. */
    if (!(t->valid_reports%16u)) periodicity(t,&out);
    return out;
}
