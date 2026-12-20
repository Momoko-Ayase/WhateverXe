// Executes the production CSB12 wrapper (tests/tgl_csb_intake.py extracts it).
// Native handlers are a bank model derived from the exact TGL donor:
// csbProcessIdleToActive 3C03C, csbProcessPreempted 3C1CC,
// csbProcessElementSwitch 3C5D8 and csbProcessActiveToIdle 3C854.
#include "kern_tgl_csb.hpp"
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define arrsize(a) (sizeof(a)/sizeof((a)[0]))
struct Fatal { std::string reason; };
static void fixturePanic(const char *format,...) {
	char text[512];va_list args;va_start(args,format);vsnprintf(text,sizeof(text),format,args);va_end(args);
	throw Fatal{text};
}
#define PANIC(module,...) fixturePanic(__VA_ARGS__)
static uint64_t ticks;
static void clock_get_uptime(uint64_t *value) {*value=++ticks;}
static void absolutetime_to_nanoseconds(uint64_t value,uint64_t *ns) {*ns=value;}
static void IODelay(unsigned) {}
static void *current_thread() {return nullptr;}
struct TGLHostRecord { uint64_t q[128] {}; volatile uint32_t ready {}; };
static struct {
	void *owner {};uint64_t barSize {};volatile uint32_t csbs {};TGLHostRecord csb[1024];
} tglHost;
static void tglHostClock(uint64_t *q) {*q=++ticks;}
static void tglHostCSBFatal(const char *reason,const uint32_t *,void * =nullptr) {throw Fatal{reason};}
struct XE { static void wrapTGLCSBProcess(void *streamer,uint32_t flags); };
#include "intake_entry.hpp"

namespace {
alignas(64) uint8_t streamer[0x1D00],owner[0x1300],descriptor[0x80],hwsp[0x1000],bar[0x1000];
// item+0x10 is the queue position retired by completion (3C292).
struct Item { uint8_t *context;uint64_t pad,stamp; };
alignas(16) uint8_t contexts[4][0x100];
Item items[8];
std::vector<unsigned> calls;
std::vector<const Item *> retired,waited;

void *&slot(unsigned bank,unsigned index) {return *reinterpret_cast<void **>(streamer+0x30+bank*16+index*8);}
uint32_t &active() {return *reinterpret_cast<uint32_t *>(streamer+0x50);}
uint32_t contextID(const void *item) {
	return *reinterpret_cast<const uint32_t *>(static_cast<const Item *>(item)->context+0x7C);
}
// ContextStatusBufferValidate 3C3E6 checks only the active bank's first item.
void validate(const TGLCSB::LegacyEntry *entry) {
	auto first=slot(active(),0);
	assert(first && "native validator: EL-null");
	assert(contextID(first)==((entry->identity>>5)&0x7FF) && "native validator: context-ID-mismatch");
}
void idleToActive(void *,const TGLCSB::LegacyEntry *) {
	calls.push_back(0);const auto old=active();active()=1-old;slot(old,0)=slot(old,1)=nullptr;
}
// Per-context in-flight element count (context+0x62): +1 per submitted element
// (prepareExecListAndSubmit 3BA1A), -1 by the handlers below. Wait-queue
// retention (moveItemToWaitQueue 3C48C) raises +0x64 instead, never +0x62.
// cursor() models the context queue's retired position (queue+0x4000).
uint16_t &inFlight(const Item *i) {return *reinterpret_cast<uint16_t *>(i->context+0x62);}
uint64_t &cursor(const Item *i) {return *reinterpret_cast<uint64_t *>(i->context+0xC0);}
void retire(const Item *i) {cursor(i)=i->stamp;retired.push_back(i);}
bool nativeWaitQueue() {return !(*reinterpret_cast<uint32_t *>(owner+0x1190)&0x18000);}
// 3C275..3C2AD: decrement the first element's context count; with completion
// (bit4) and an old count of 1, retire the queue up to item+0x10. This is
// before and independent of 0x8000. 3C2F0: lite restore (0x8000) skips the
// rest. Otherwise an unfinished first element is retained (3C30F); a second
// element's context count is decremented (3C325..3C331) and the element is
// retained unless its context isEqualTo (3C35B) the new queue's first (3C398).
// 3C39D: the old bank is dropped.
void preempted(void *,const TGLCSB::LegacyEntry *entry) {
	calls.push_back(1);validate(entry);
	auto first=static_cast<const Item *>(slot(active(),0));
	const auto count=inFlight(first)--;
	if (entry->flags&0x10 && count==1) retire(first);
	if (!(entry->flags&0x8000)) {
		if (!(entry->flags&0x10)) waited.push_back(first);
		if (auto second=static_cast<const Item *>(slot(active(),1))) {
			--inFlight(second);
			auto next=static_cast<const Item *>(slot(1-active(),0));
			assert(next && "native compares the second element with the new queue's first");
			if (second->context!=next->context) waited.push_back(second);
		}
	}
	const auto old=active();active()=1-old;slot(old,0)=slot(old,1)=nullptr;
}
// 3C77E: a wait (bit7) is retained when native wait queues are enabled;
// 3C7BA: otherwise the first element retires; 3C7F8: its count is decremented.
void elementSwitch(void *,const TGLCSB::LegacyEntry *entry) {
	calls.push_back(2);validate(entry);
	auto first=static_cast<const Item *>(slot(active(),0));
	auto second=slot(active(),1);
	assert(second && "native ElementSwitch dereferences the second item at 3C612");
	if (!(entry->flags&0x80)) retire(first);
	else if (nativeWaitQueue()) waited.push_back(first);
	--inFlight(first);
	slot(active(),0)=second;slot(active(),1)=nullptr;
}
// 3C930: a wait (bit7) is retained when native wait queues are enabled.
// 3C969: only with owner+0x1194 bit7, a second element's count is decremented
// and it is retained unless isEqualTo the pending first; otherwise it is
// dropped with the bank. 3C9F5: completion retires the first; 3CA33: its
// count is decremented; 3CA5F: the bank is cleared.
void activeToIdle(void *,const TGLCSB::LegacyEntry *entry) {
	calls.push_back(3);validate(entry);
	auto first=static_cast<const Item *>(slot(active(),0));
	if (entry->flags&0x80 && nativeWaitQueue()) waited.push_back(first);
	auto second=static_cast<const Item *>(slot(active(),1));
	if (owner[0x1194]&0x80 && second) {
		--inFlight(second);
		auto next=static_cast<const Item *>(slot(1-active(),0));
		if (!next || next->context!=second->context) waited.push_back(second);
	}
	if (!(entry->flags&0x80)) retire(first);
	--inFlight(first);
	slot(active(),0)=slot(active(),1)=nullptr;
}
unsigned wakes;
void wake(void *object,bool,unsigned domains) {assert(object==owner && domains==7);++wakes;}

void fresh(uint8_t engine,uint32_t ownerFlags) {
	memset(streamer,0,sizeof(streamer));memset(owner,0,sizeof(owner));memset(descriptor,0,sizeof(descriptor));
	memset(hwsp,0,sizeof(hwsp));memset(bar,0,sizeof(bar));memset(contexts,0,sizeof(contexts));
	calls.clear();retired.clear();waited.clear();tglHost.csbs=0;
	for (auto &e:tglCSBEngines) e.alias={};
	tglCSBAliasReceiptCount=0;memset(tglCSBAliasReceipts,0,sizeof(tglCSBAliasReceipts));
	*reinterpret_cast<uint8_t **>(streamer+0x10)=owner;
	*reinterpret_cast<uint8_t **>(streamer+0x28)=descriptor;
	*reinterpret_cast<uint8_t **>(streamer+0x68)=hwsp;
	*reinterpret_cast<uint8_t **>(owner+0x1240)=bar;
	memcpy(owner+0x1190,&ownerFlags,sizeof(ownerFlags));
	descriptor[0]=engine;
	const uint32_t pointer=0x100,entries=0x200,mode=0x300;
	memcpy(descriptor+0x25,&pointer,4);memcpy(descriptor+0x29,&entries,4);memcpy(descriptor+0x39,&mode,4);
	tglHost.owner=owner;tglHost.barSize=0x1000000;
	tglCSBForceWake[0]=tglCSBForceWake[1]=wake;
	tglCSBMethods[0]=idleToActive;tglCSBMethods[1]=preempted;tglCSBMethods[2]=elementSwitch;tglCSBMethods[3]=activeToIdle;
	tglCSBInitialize(streamer);
}
Item *item(unsigned index,unsigned context,uint32_t id) {
	*reinterpret_cast<uint32_t *>(contexts[context]+0x7C)=id;
	// Nonzero queue positions, so a retirement visibly moves the cursor.
	items[index]={contexts[context],0,0x100+index};return &items[index];
}
// prepareExecListAndSubmit 3BA1A: each submitted element raises its context count.
void pending(Item *first,Item *second=nullptr) {
	slot(1-active(),0)=first;slot(1-active(),1)=second;
	for (auto i:{first,second}) if (i) ++inFlight(i);
}
// One hardware CSB write and interrupt: publish the entry, then the HWSP tail.
void publish(uint64_t raw) {
	const auto next=(*reinterpret_cast<uint32_t *>(streamer+0x1C04)+1)%TGLCSB::Capacity;
	memcpy(hwsp+0x40+next*8,&raw,8);memcpy(hwsp+0xBC,&next,4);
	XE::wrapTGLCSBProcess(streamer,0);
	assert(*reinterpret_cast<uint32_t *>(streamer+0x1C04)==next);
	uint64_t poisoned;memcpy(&poisoned,hwsp+0x40+next*8,8);assert(poisoned==TGLCSB::Sentinel);
}
void event(uint64_t raw) {
	try {publish(raw);}
	catch (const Fatal &f) {fprintf(stderr,"unexpected fatal: %s\n",f.reason.c_str());assert(!"valid CSB event reached fatal");}
}
std::string fatal(uint64_t raw) {
	try {publish(raw);} catch (const Fatal &f) {return f.reason;}
	return {};
}
using Calls=std::vector<unsigned>;
using Items=std::vector<const Item *>;
}

int main() {
	// 2026-12-08 RCS: lite restore of ID7 submits two elements of that context;
	// the first completes and the second continues without a new queue.
	fresh(0,0);
	auto a=item(0,0,7),b=item(1,0,7),c=item(2,0,7);
	pending(a);event(0x03FF800000038001ULL);
	pending(b,c);event(0x0003800500038001ULL);
	assert(slot(active(),0)==b && slot(active(),1)==c);
	event(0x0003800000038000ULL);
	assert((calls==Calls{0,1,2}) && (retired==Items{b}) && waited.empty());
	assert(slot(active(),0)==c && !slot(active(),1) && !slot(1-active(),0));
	event(0x0003800003FF8000ULL);
	assert((calls==Calls{0,1,2,3}) && (retired==Items{b,c}) && !slot(active(),0));
	assert(tglHost.csbs==4 && tglHost.csb[2].q[45]==3 && tglHost.csb[2].q[51]==1);
	puts("PASS 2026-12-08 RCS lite restore then same-context element completion");

	// 2026-12-04/2026-12-07 RCS ID5: two lite restores precede the switch.
	fresh(0,0);
	a=item(0,0,5);b=item(1,0,5);c=item(2,0,5);auto d=item(3,0,5),e=item(4,0,5);
	pending(a);event(0x03FF800000028001ULL);
	pending(b,c);event(0x0002800500028001ULL);
	pending(d,e);event(0x0002800500028001ULL);
	event(0x0002800000028000ULL);
	assert((calls==Calls{0,1,1,2}) && (retired==Items{d}) && slot(active(),0)==e);
	puts("PASS ID5 repeated lite restore then same-context element completion");

	// 2026-12-07 21:04 RCS: a different-context element switch (5->7), then
	// a lite restore and the same-context switch must keep the PRM8 path.
	fresh(0,0);
	a=item(0,0,5);b=item(1,1,7);c=item(2,1,7);d=item(3,1,7);
	pending(a,b);event(0x03FF800000028001ULL);
	event(0x0002800000038000ULL);
	assert((retired==Items{a}) && slot(active(),0)==b);
	pending(c,d);event(0x0003800500038001ULL);
	event(0x0003800000038000ULL);
	assert((calls==Calls{0,2,1,2}) && (retired==Items{a,c}) && slot(active(),0)==d);
	puts("PASS 2026-12-07 RCS mixed and same-context element completion");

	// 2026-12-07 08:14 engine2: same-context element switch on a signal-mode
	// semaphore wait. The donor keeps the waiter in its native wait queue.
	fresh(2,0);
	a=item(0,0,11);b=item(1,0,11);
	pending(a,b);event(0x03FF800000058019ULL);
	event(0x000580040005801CULL);
	assert((calls==Calls{0,2}) && retired.empty() && (waited==Items{a}) && slot(active(),0)==b);
	puts("PASS 2026-12-07 engine2 same-context semaphore element wait");

	// A single active element cannot perform an element switch. Preserve the
	// fatal before native dereferences its absent second item.
	fresh(0,0);
	a=item(0,0,5);pending(a);event(0x03FF800000028001ULL);
	assert(fatal(0x0002800000028000ULL)=="ElementSwitch-second-item-null");
	assert((calls==Calls{0}) && retired.empty() && slot(active(),0)==a);
	puts("PASS missing second element remains fatal before native dispatch");

	// PRM8/9 define no preempt detail; polling waits and disabled native wait
	// queues still have no correct handler. None may reach native.
	struct Rejected { uint64_t raw;uint32_t flags; } rejected[] {
		{0x0002800500028000ULL,0},     // same ID, no new queue, detail5
		{0x0002800600028000ULL,0},     // reserved detail
		{0x0002800400028000ULL,0},     // detail4 polling wait
		{0x0002800100028000ULL,0},     // detail1 wait
		{0x0002800400028004ULL,0x8000} // signal wait with native retention disabled
	};
	for (const auto &r:rejected) {
		fresh(0,r.flags);a=item(0,0,5);b=item(1,0,5);pending(a,b);event(0x03FF800000028001ULL);
		const auto reason=fatal(r.raw);
		assert(reason.rfind("CSB12-intake e=0 error=4 ",0)==0);
		assert((calls==Calls{0}) && retired.empty() && waited.empty() && slot(active(),1)==b);
	}
	puts("PASS invalid, preempt and unretained wait variants remain rejected");

	// 2026-12-19 16:54 RCS: a new context reused live ID 0x78. The new queue
	// preempted the running context (detail 5) with another context of the
	// same ID. Native lite restore dropped the running element (stamp index
	// 11) without retirement or retention; its waiter never completed.
	const uint64_t aliasedPreempt=0x003C0005003C0001ULL;
	alignas(16) static uint8_t rings[2][0x40] {};
	*reinterpret_cast<uint32_t *>(rings[0]+0x38)=11;*reinterpret_cast<uint32_t *>(rings[1]+0x38)=20;
	auto ring=[&](unsigned context,unsigned r) {*reinterpret_cast<uint8_t **>(contexts[context]+0xB0)=rings[r];};
	fresh(0,0);
	a=item(0,0,0x78);b=item(1,1,0x78);ring(0,0);ring(1,1);
	pending(a);event(0x03FF8000003C0001ULL);
	pending(b);event(aliasedPreempt);
	assert((calls==Calls{0,1}) && retired.empty() && (waited==Items{a}));
	assert(slot(active(),0)==b && !slot(1-active(),0));
	assert(tglHost.csb[1].q[18]==0x2); // NewQueue preempt, no 0x8000
	{
		const auto &s=tglCSBEngines[0].alias;
		assert(s.liteRestores==1 && s.aliased==1 && !s.unverified && tglCSBAliasReceiptCount==1);
		const auto q=tglCSBAliasReceipts[0].q;
		assert(q[1]==(0|(uint64_t(TGLCSB::Kind::NewQueuePreempt)<<8)|(5ULL<<16)|(uint64_t(1-active())<<24)));
		assert(q[2]==aliasedPreempt && q[3]==reinterpret_cast<uintptr_t>(a) && q[4]==reinterpret_cast<uintptr_t>(contexts[0]));
		assert(q[5]==11 && q[6]==reinterpret_cast<uintptr_t>(b) && q[7]==reinterpret_cast<uintptr_t>(contexts[1]) && q[8]==20 && q[9]==1);
	}
	puts("PASS 2026-12-19 aliased ID preemption retains the running element");

	// Same aliased switch with a second running element of the first context:
	// both preempted elements are retained; the new queue becomes active.
	fresh(0,0);
	a=item(0,0,0x78);c=item(2,0,0x78);b=item(1,1,0x78);
	pending(a,c);event(0x03FF8000003C0001ULL);
	pending(b);event(aliasedPreempt);
	assert((waited==Items{a,c}) && retired.empty() && slot(active(),0)==b);
	puts("PASS aliased preemption retains both running elements");

	// Detail 0: the running context completed before the aliased switch. Its
	// only in-flight element (count 1) retires the queue; nothing is retained.
	fresh(0,0);
	a=item(0,0,0x78);b=item(1,1,0x78);
	pending(a);event(0x03FF8000003C0001ULL);
	pending(b);event(0x003C0000003C0001ULL);
	assert((retired==Items{a}) && waited.empty() && slot(active(),0)==b);
	assert(cursor(a)==a->stamp && !inFlight(a) && inFlight(b)==1);
	assert(tglHost.csb[1].q[18]==0x12 && tglCSBEngines[0].alias.aliased==1);
	puts("PASS aliased completed switch retires its only in-flight element");

	// Detail 0 with a second running element of the same context (count 2):
	// native does not retire, and the unfinished second element is retained.
	// Both old elements leave the bank, so the context count drops to 0.
	// The lite-restore flag skipped that retention and dropped it.
	fresh(0,0);
	a=item(0,0,0x78);c=item(2,0,0x78);b=item(1,1,0x78);
	pending(a,c);event(0x03FF8000003C0001ULL);
	pending(b);event(0x003C0000003C0001ULL);
	assert(retired.empty() && (waited==Items{c}) && !cursor(a) && !inFlight(a));
	assert(tglHost.csb[1].q[18]==0x12);
	puts("PASS aliased completed switch retains the second running element");

	// The retained element is resubmitted and completes through further
	// aliased switches: each completion is the context's last in-flight
	// element and moves its queue cursor (review counterexample).
	fresh(0,0);
	a=item(0,0,7);c=item(2,0,7);b=item(1,1,7);d=item(3,2,7);
	pending(a,c);event(0x03FF800000038001ULL);
	pending(b);event(0x0003800000038001ULL);
	assert((waited==Items{c}) && retired.empty() && !inFlight(a) && inFlight(b)==1);
	pending(c);
	assert(inFlight(c)==1);
	event(0x0003800000038001ULL);
	assert((retired==Items{b}) && cursor(b)==b->stamp && !inFlight(b) && slot(active(),0)==c);
	pending(d);event(0x0003800000038001ULL);
	assert((retired==Items{b,c}) && cursor(c)==c->stamp && c->stamp==0x102 && !inFlight(c));
	assert(slot(active(),0)==d && inFlight(d)==1 && tglCSBEngines[0].alias.aliased==3);
	for (unsigned i=1;i<=3;++i) assert(tglHost.csb[i].q[18]==0x12);
	puts("PASS resubmitted retained element retires through aliased switches");

	// Retirement precedes the lite-restore test (3C283..3C2F0) and depends on
	// the context count. A genuine completed lite restore resubmits the
	// context, so the count is above 1 and native neither retires nor retains.
	fresh(0,0);
	a=item(0,0,7);b=item(1,0,7);
	pending(a);event(0x03FF800000038001ULL);
	pending(b);event(0x0003800000038001ULL);
	assert(tglHost.csb[1].q[18]==0x8012 && retired.empty() && waited.empty() && !cursor(a) && inFlight(a)==1);
	// With no pending element (unverified), the flag is still 0x8012 and the
	// last in-flight element retires despite the lite-restore flag.
	fresh(0,0);
	a=item(0,0,7);
	pending(a);event(0x03FF800000038001ULL);
	event(0x0003800000038001ULL);
	assert(tglHost.csb[1].q[18]==0x8012 && (retired==Items{a}) && waited.empty() && cursor(a)==a->stamp);
	assert(tglCSBEngines[0].alias.unverified==1 && !tglCSBEngines[0].alias.aliased);
	puts("PASS completed lite restore retires only the last in-flight element");

	// ActiveToIdle with a second element: native accounts for it only when
	// owner+0x1194 bit7 is set (3C96D); otherwise the bank drops it uncounted.
	for (const bool second:{false,true}) {
		fresh(0,0);owner[0x1194]=second ? 0x80 : 0;
		a=item(0,0,7);c=item(2,0,7);
		pending(a,c);event(0x03FF800000038001ULL);
		event(0x0003800003FF8000ULL);
		assert((calls==Calls{0,3}) && (retired==Items{a}) && cursor(a)==a->stamp);
		assert(second ? (waited==Items{c}) && !inFlight(a) : waited.empty() && inFlight(a)==1);
		assert(!slot(active(),0) && !slot(active(),1));
	}
	puts("PASS ActiveToIdle accounts for a second element only with owner bit");

	// Every engine shares the streamer and native Preempted handler: an
	// aliased switch on another engine is corrected in the same way.
	for (uint8_t engine:{1,2,3,4,5}) {
		fresh(engine,0);
		a=item(0,0,0x78);b=item(1,1,0x78);ring(0,0);ring(1,1);
		pending(a);event(0x03FF8000003C0001ULL);
		pending(b);event(aliasedPreempt);
		assert((waited==Items{a}) && retired.empty() && slot(active(),0)==b);
		assert(tglHost.csb[1].q[18]==0x2 && tglCSBEngines[engine].alias.aliased==1 && !tglCSBEngines[0].alias.liteRestores);
		assert((tglCSBAliasReceipts[0].q[1]&0xFF)==engine);
	}
	puts("PASS aliased preemption is corrected on every engine");

	// Reserved details 6..15 have no PRM switch. An aliased one keeps the
	// existing lite-restore entry and native call, as before the fix.
	for (unsigned detail=6;detail<=15;++detail) {
		fresh(0,0);
		a=item(0,0,0x78);b=item(1,1,0x78);
		pending(a);event(0x03FF8000003C0001ULL);
		pending(b);event(0x003C0000003C0001ULL|uint64_t(detail)<<32);
		assert((calls==Calls{0,1}) && retired.empty() && waited.empty() && slot(active(),0)==b);
		assert(tglHost.csb[1].q[18]==0x8002);
		const auto &s=tglCSBEngines[0].alias;
		assert(s.liteRestores==1 && s.reserved==1 && !s.aliased && !tglCSBAliasReceiptCount);
	}
	puts("PASS aliased reserved details keep the existing lite-restore path");

	// A genuine lite restore keeps the existing path and only counts it.
	fresh(0,0);
	a=item(0,0,7);b=item(1,0,7);
	pending(a);event(0x03FF800000038001ULL);
	pending(b);event(0x0003800500038001ULL);
	assert(retired.empty() && waited.empty() && slot(active(),0)==b);
	assert(tglHost.csb[1].q[18]==0x8002);
	{
		const auto &s=tglCSBEngines[0].alias;
		assert(s.liteRestores==1 && !s.aliased && !s.unverified && !tglCSBAliasReceiptCount);
	}
	puts("PASS same-context lite restore keeps native resubmission");

	// No pending element to compare: keep the existing lite-restore handling.
	fresh(0,0);
	a=item(0,0,7);
	pending(a);event(0x03FF800000038001ULL);
	event(0x0003800500038001ULL);
	assert(retired.empty() && waited.empty() && tglHost.csb[1].q[18]==0x8002);
	assert(tglCSBEngines[0].alias.unverified==1 && !tglCSBEngines[0].alias.aliased);
	puts("PASS lite restore without a pending element stays unverified");

	// TGLCSBAliasLive publishes a receipt only after its ready flag: a slot
	// already counted but still being written is copied as zeros.
	{
		fresh(0,0);
		a=item(0,0,0x78);b=item(1,1,0x78);
		pending(a);event(0x03FF8000003C0001ULL);
		pending(b);event(aliasedPreempt);
		tglCSBEngines[3].alias={5,1,2,3};
		auto &partial=tglCSBAliasReceipts[1].q;
		tglCSBAliasReceiptCount=2;partial[0]=99;partial[2]=aliasedPreempt;
		uint64_t out[tglCSBAliasWords];
		const auto words=tglCSBAliasCopy(out);
		assert(words==2+6*4+2*10 && out[0]==2 && out[1]==2);
		assert(out[2]==1 && out[3]==1 && !out[4] && !out[5]);
		assert(out[2+3*4]==5 && out[3+3*4]==1 && out[4+3*4]==2 && out[5+3*4]==3);
		const auto r=out+2+6*4;
		assert(r[2]==aliasedPreempt && r[9]==1 && !memcmp(r,tglCSBAliasReceipts[0].q,80));
		for (unsigned i=10;i<20;++i) assert(!r[i]);
		partial[9]=1;
		assert(tglCSBAliasCopy(out)==words && r[10]==99 && r[19]==1);
		// Beyond the receipt capacity, only the count grows.
		tglCSBAliasReceiptCount=40;
		assert(tglCSBAliasCopy(out)==2+6*4+16*10 && out[1]==40);
	}
	puts("PASS alias receipts are published only after their ready flag");
}
