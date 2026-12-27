#include <assert.h>
#include <stdio.h>
#include "admission.h"

int main(void)
{
    for (unsigned q=0; q<=8; q++) {
        for (unsigned start=0; start<8; start++) {
            unsigned phase=start, count=0;
            for (unsigned i=0; i<8; i++)
                count+=admit_third(q,&phase);
            assert(count==q && phase==start);
        }
        assert(next_quota(q,12,2000)==q);
        assert(next_quota(q,16,2000)==q);
        assert(next_quota(q,30,999)==q);
    }
    unsigned q=4;
    for (unsigned i=0;i<10;i++) q=next_quota(q,6,1500);
    assert(q==8);
    for (unsigned i=0;i<10;i++) q=next_quota(q,22,1500);
    assert(q==0);
    q=7;
    assert(assist_quota(q,5)==7);
    q=assist_quota(q,4);
    assert(q==8 && assist_quota(q,9)==8);
    q=assist_quota(q,10);
    assert(q==7 && assist_quota(q,100)==7);
    puts("PASS admission quotas, phases, hysteresis and bounds");
}
