/* Offline only. Link the exact KMD scheduler under test; do not access a GPU.
 * One opportunity is one completed job, not a fixed wall-clock period.
 * Each of two processes has at most one outstanding synchronous compute IB.
 * Each can refill while the other process's IB runs. The graphics producer
 * has one outstanding normal-priority job. Preserve FIFO within each ring.
 */
#include <assert.h>
#include <stdio.h>
#include "a740_sched.h"

enum client { COMPUTE_A, COMPUTE_B, GRAPHICS, COMPOSITOR, CLIENTS };
typedef struct { unsigned client, fence, created; } job;
typedef struct { job q[CLIENTS]; unsigned head, size; } fifo;
typedef struct {
    A740_SCHED_STATE hw;
    fifo ring[A740_NR_RINGS];
    unsigned seq, completed[CLIENTS], pending[CLIENTS], high_wait[CLIENTS];
    unsigned compute_prio;
} simulation;
static void enqueue(simulation *s, unsigned who, unsigned step) {
    unsigned prio = who == COMPOSITOR ? 0 : (who == GRAPHICS ? 2 : s->compute_prio);
    fifo *f=&s->ring[prio];
    assert(!s->pending[who] && f->size < CLIENTS);
    const job j={who,++s->seq,step};
    f->q[(f->head+f->size++)%CLIENTS]=j;
    s->pending[who]=1;
    A740SchedOnSubmit(&s->hw,prio,j.fence);
    assert(s->hw.rings[prio].pending_count==f->size);
}
static unsigned retire(simulation *s, unsigned step) {
    const unsigned r=A740SchedPickNextRing(&s->hw);
    if (s->hw.cur_ring!=r) {
        assert(A740SchedBeginPreempt(&s->hw,r)==1);
        assert(A740SchedMarkPending(&s->hw)==0);
        assert(A740SchedCompletePreempt(&s->hw)==0);
    }
    fifo *f=&s->ring[r];
    assert(f->size && s->hw.cur_ring==r);
    job j=f->q[f->head]; f->head=(f->head+1)%CLIENTS; f->size--;
    assert(j.fence > s->hw.rings[r].completed_fence);
    A740SchedOnComplete(&s->hw,r,j.fence);
    assert(s->hw.rings[r].pending_count==f->size);
    s->completed[j.client]++;
    s->pending[j.client]=0;
    unsigned age=step+1-j.created;
    if (age>s->high_wait[j.client]) s->high_wait[j.client]=age;
    return j.client;
}
static void run(unsigned prio,unsigned period,unsigned phase,unsigned verbose) {
    simulation s={0}; s.compute_prio=prio; s.seq=2051; A740SchedInit(&s.hw);
    enqueue(&s,COMPUTE_A,0); enqueue(&s,COMPUTE_B,0); enqueue(&s,GRAPHICS,0);
    assert(s.seq==2054);
    unsigned expected=0, steps=1000;
    for (unsigned i=0;i<steps;i++) {
        int comp=((i+phase)%period==0);
        if (comp) { enqueue(&s,COMPOSITOR,i); expected++; }
        unsigned who=retire(&s,i);
        if (comp) assert(who==COMPOSITOR);
        if (who!=COMPOSITOR) enqueue(&s,who,i+1);
    }
    assert(s.completed[COMPOSITOR]==expected && s.high_wait[COMPOSITOR]==1);
    if (prio==1) {
        assert(s.completed[GRAPHICS]==0 && s.hw.rings[2].submitted_fence==2054 && s.hw.rings[2].completed_fence==0);
    } else {
        assert(s.completed[GRAPHICS]==(steps-expected)/3 && s.high_wait[GRAPHICS]<=6);
    }
    assert(s.completed[COMPUTE_A] && s.completed[COMPUTE_B]);
    if(verbose) printf("priority=%u steps=%u compute_A=%u compute_B=%u graphics=%u compositor=%u max_graphics_wait=%u%s\n",prio,steps,s.completed[COMPUTE_A],s.completed[COMPUTE_B],s.completed[GRAPHICS],s.completed[COMPOSITOR],s.completed[GRAPHICS]?s.high_wait[GRAPHICS]:steps,s.completed[GRAPHICS]?"":"+ (still pending)");
    for(unsigned i=0;i<3;i++) retire(&s,steps+i);
    for(unsigned r=0;r<A740_NR_RINGS;r++) assert(!s.hw.rings[r].pending_count && !s.ring[r].size);
    assert(s.completed[GRAPHICS]);
}
int main(void) {
    unsigned pairs=0;
    for(unsigned period=2;period<=32;period++) for(unsigned phase=0;phase<period;phase++) {
        for(unsigned prio=1;prio<=2;prio++) run(prio,period,phase,period==10 && !phase);
        pairs++;
    }
    printf("PASS %u pairs under varying compositor periods and phases. Offline scheduling model only.\n",pairs);
    return 0;
}
