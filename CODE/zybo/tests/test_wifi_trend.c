#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "wifi_trend.h"
static WifiTrend t;
int main(void) {
    WifiReport r={0}; r.elapsed_ms=900; r.exam_id=7;
    assert(wifi_parse_report("{\"kind\":\"rf_done\",\"grant\":40,\"ok\":true,\"count\":44,\"data\":1,\"dropped\":36}",40,&r)==1);
    assert(r.valid && r.count==44 && r.data==1 && r.elapsed_ms==900 && r.exam_id==7);
    assert(wifi_parse_report(" { \"data\": 2, \"grant\":40,\"count\":5,\"ok\":true,\"kind\":\"rf_done\",\"dropped\":0 } ",40,&r)==1);
    assert(wifi_parse_report("{\"kind\":\"rf_done\",\"grant\":40,\"ok\":false,\"count\":0,\"dropped\":0}",40,&r)==1 && !r.valid);
    assert(wifi_parse_report("{\"kind\":\"packet\",\"frame\":\"data\"}",40,&r)==0);
    ApSnapshot ap={0};
    assert(wifi_parse_ap("{\"kind\":\"ap\",\"grant\":40,\"slot\":2,\"learned\":true,\"alias\":\"abcdef01\",\"count\":20,\"data\":2,\"ba\":8,\"air_us\":1500}",40,&ap)==1);
    assert(ap.present && ap.learned && ap.slot==2 && ap.alias==0xabcdef01u && ap.ba==8 && ap.duration_sum_us==1500);
    assert(wifi_parse_ap("{\"kind\":\"ap\",\"grant\":40,\"slot\":1,\"learned\":false,\"alias\":\"00000000\",\"count\":0,\"data\":0,\"ba\":0,\"air_us\":0,\"beacon_ago\":0}",40,&ap)==1 && !ap.learned);
    assert(wifi_parse_ap("{\"kind\":\"ap\",\"grant\":40,\"slot\":3,\"learned\":true,\"alias\":\"abcdef01\",\"count\":20,\"data\":2,\"ba\":8,\"air_us\":1500}",40,&ap)==-1);
    assert(wifi_parse_ap("{\"kind\":\"ap\",\"grant\":40,\"slot\":1,\"learned\":true,\"alias\":\"zzzzzzzz\",\"count\":20,\"data\":2,\"ba\":8,\"air_us\":1500}",40,&ap)==-1);
    assert(wifi_parse_ap("{\"kind\":\"rf_done\",\"grant\":40,\"ok\":false}",40,&ap)==0);
    const char *bad[]={
        "{\"kind\":\"rf_done\",\"grant\":41,\"ok\":true,\"count\":4,\"data\":1,\"dropped\":0}",
        "{\"kind\":\"rf_done\",\"grant\":40,\"ok\":true,\"count\":4,\"dropped\":0}",
        "{\"kind\":\"rf_done\",\"grant\":40,\"ok\":true,\"count\":4,\"data\":5,\"dropped\":0}",
        "{\"kind\":\"rf_done\",\"grant\":40,\"ok\":true,\"count\":4294967296,\"data\":1,\"dropped\":0}",
        "{\"kind\":\"rf_done\",\"grant\":40,\"ok\":true,\"count\":-1,\"data\":1,\"dropped\":0}",
        "{\"kind\":\"rf_done\",\"grant\":40,\"ok\":false,\"grant\":40}",
        "{\"kind\":\"rf_done\",\"grant\":40,\"ok\":false}trailing",
        "{\"kind\":\"rf_done\",\"grant\":40,\"ok\":false,}",
        "{\"kind\":\"rf_done\",\"grant\":40,\"ok\":false"
    };
    for(unsigned i=0;i<sizeof bad/sizeof *bad;++i) assert(wifi_parse_report(bad[i],40,&r)==-1);
    wifi_trend_reset(&t,7); r.valid=true; r.count=10; r.data=1;
    TrendResult result={0};
    for(unsigned i=0;i<BASELINE_SAMPLES;++i) {r.elapsed_ms=i*300;result=wifi_trend_add(&t,&r);}
    assert(result.baseline_ready && fabs(result.baseline-10)<1e-9 && !result.unusual_activity);
    for(unsigned i=0;i<3;++i) {r.elapsed_ms+=300;r.count=100;result=wifi_trend_add(&t,&r);}
    assert(result.unusual_activity && result.delta==90);
    r.valid=false; result=wifi_trend_add(&t,&r);
    assert(!result.unusual_activity && t.invalid_reports==1 && t.history_n==0);
    wifi_trend_reset(&t,8); r.valid=true;
    for(unsigned i=0;i<128;++i) {r.elapsed_ms=i*300;r.count=(i%10<3)?50:5;result=wifi_trend_add(&t,&r);}
    assert(result.period_valid && fabs(result.period_ms-3000)<1 && result.correlation>0.99);
    wifi_trend_reset(&t,9);
    for(unsigned i=0;i<128;++i) {r.elapsed_ms=i*1000;r.count=(i%10<3)?50:5;result=wifi_trend_add(&t,&r);}
    assert(!result.period_valid);
    wifi_trend_reset(&t,10);
    r.elapsed_ms=60000;r.count=7;wifi_trend_add(&t,&r);
    assert(t.minutes[1].valid_reports==1 && t.minutes[0].reports==0);
    r.elapsed_ms=TREND_MINUTES*60000u;wifi_trend_add(&t,&r);
    assert(t.valid_reports==2); /* out-of-range minute does not corrupt storage */
    puts("PASS: JSON validation, legacy + AP/BA/Duration protocol, baseline, sustained change, periodicity, gaps, minute bounds");
    return 0;
}
