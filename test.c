#define _GNU_SOURCE
#include <pthread.h>
#include <stdatomic.h>
#include <signal.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#define CHECK(x) do { if(!(x)){printf("FAIL line %d: %s errno=%d\n",__LINE__,#x,errno); exit(1);} } while(0)
#define DEV "/dev/sbpipe0"
static int f, r, w;
static char a[128], b[128], out[128];
static atomic_int done, started;
static int op, result, err;
static pthread_t thread;
static void signal_handler(int sig){(void)sig;}
static void *worker(void *unused){
    (void)unused;
    struct pollfd p={f,op==3?POLLIN:POLLOUT,0};
    started=1;
    if(op==0) result=read(r,out,5);
    else if(op<=2) result=write(w,b,op==1?100:64);
    else result=poll(&p,1,2000)==1 && (p.revents&p.events);
    err=errno;
    done=1;
    return NULL;
}
static void pending(int mode){
    started=done=0; op=mode;
    CHECK(!pthread_create(&thread,NULL,worker,NULL));
    while(!started) usleep(1000);
    usleep(150000);
    CHECK(!done);
}
static void finish(int expected){
    CHECK(!pthread_join(thread,NULL) && result==expected);
}
static int ready(void){
    struct pollfd p={f,POLLIN|POLLOUT,0};
    CHECK(poll(&p,1,0)>=0);
    return p.revents;
}
struct record {uint32_t magic,id; uint64_t seq; unsigned char data[44]; uint32_t sum;};
_Static_assert(sizeof(struct record)==64,"record size");
static struct record record(long id,uint64_t seq){
    struct record x={0x514e3236,id,seq,{0},0};
    for(int i=0;i<44;i++){
        x.data[i]=(seq>>(8*(i%8)))+id*31+i;
        x.sum=x.sum*33+x.data[i];
    }
    return x;
}
static atomic_uchar seen[4][1<<23];
static atomic_int stop;
static long sent[4],received[4];
static pthread_barrier_t barrier;
static void *flow(void *arg){
    long i=(long)arg;
    pthread_barrier_wait(&barrier);
    if(i<4){
        while(!stop){
            struct record x=record(i,sent[i]);
            CHECK(write(w,&x,64)==64);
            sent[i]++;
        }
    }else{
        struct record x;
        ssize_t n;
        while((n=read(r,&x,64))>0){
            CHECK(n==64 && x.id<4 && x.seq<(1u<<26));
            struct record y=record(x.id,x.seq);
            CHECK(!memcmp(&x,&y,64));
            int bit=1<<(x.seq%8);
            CHECK(!(atomic_fetch_or(&seen[x.id][x.seq/8],bit)&bit));
            received[i-4]++;
        }
        CHECK(n==0);
    }
    return NULL;
}
static double now(void){
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec+t.tv_nsec/1e9;
}
static void stress(void){
    pthread_t t[8];
    CHECK(!pthread_barrier_init(&barrier,NULL,9));
    for(long i=0;i<8;i++) CHECK(!pthread_create(t+i,NULL,flow,(void*)i));
    pthread_barrier_wait(&barrier);
    double start=now();
    sleep(61);
    stop=1;
    for(int i=0;i<4;i++) CHECK(!pthread_join(t[i],NULL));
    double duration=now()-start;
    close(w);
    for(int i=4;i<8;i++) CHECK(!pthread_join(t[i],NULL));
    long total=0,read_total=0;
    for(int i=0;i<4;i++){
        printf("W%d=%ld R%d=%ld\n",i,sent[i],i,received[i]);
        CHECK(sent[i]>0 && received[i]>0);
        total+=sent[i]; read_total+=received[i];
        for(long j=0;j<sent[i];j++) CHECK(seen[i][j/8]&(1<<(j%8)));
    }
    CHECK(duration>=60 && total==read_total);
    printf("TC14 PASS seconds=%.3f written=%ld read=%ld missing=0 duplicate=0 corrupt=0\n",duration,total,read_total);
}
int main(int argc,char **argv){
    setbuf(stdout,NULL);
    alarm(100);
    memset(a,'A',128); memset(b,'B',128);
    r=open(DEV,O_RDONLY); w=open(DEV,O_WRONLY);
    CHECK(r>=0 && w>=0);
    if(argc>1 && !strcmp(argv[1],"stress")){stress(); return 0;}
    pending(0);
    puts("TC05 pending before write HELLO");
    CHECK(write(w,"HELLO",5)==5);
    finish(5); CHECK(!memcmp(out,"HELLO",5));
    puts("TC05 PASS wake HELLO");
    pending(0); close(w); finish(0);
    puts("TC06 PASS last writer closed: EOF");
    f=open(DEV,O_RDWR|O_NONBLOCK); CHECK(f>=0);
    CHECK(lseek(f,0,SEEK_SET)==-1 && errno==ESPIPE);
    CHECK(write(f,"ABCDEF",6)==6 && read(f,out,2)==2 && !memcmp(out,"AB",2));
    CHECK(read(f,out,8)==4 && !memcmp(out,"CDEF",4));
    close(f); CHECK(read(r,out,1)==0);
    puts("TC01 PASS AB CDEF EOF ESPIPE");
    f=open(DEV,O_RDWR|O_NONBLOCK); w=open(DEV,O_WRONLY);
    int g=open("/dev/sbpipe1",O_RDWR|O_NONBLOCK);
    CHECK(g>=0 && write(f,a,1)==1 && read(g,out,1)<0 && errno==EAGAIN);
    CHECK(write(g,b,1)==1 && read(f,out,1)==1 && *out=='A');
    CHECK(read(g,out,1)==1 && *out=='B'); close(g);
    puts("TC02 PASS independent A/B");
    CHECK(write(f,a,100)==100 && write(f,b,100)==28);
    CHECK(read(f,out,128)==128 && !memcmp(out,a,100) && !memcmp(out+100,b,28));
    puts("TC07 PASS wrap 100A + 28B");
    CHECK(write(f,a,128)==128); pending(1);
    CHECK(read(f,out,3)==3); finish(3);
    CHECK(read(f,out,128)==128 && !memcmp(out,a,125) && !memcmp(out+125,b,3));
    puts("TC08 PASS full then freed 3 wrote 3");
    CHECK(write(f,a,100)==100); pending(2);
    CHECK(read(f,out,35)==35); usleep(150000); CHECK(!done);
    CHECK(read(f,out,1)==1); finish(64);
    CHECK(read(f,out,128)==128 && !memcmp(out,a,64) && !memcmp(out+64,b,64));
    puts("TC09 PASS pending at 28 and 63, wrote 64 at 64");
    CHECK(read(f,out,1)<0 && errno==EAGAIN);
    CHECK(write(f,a,100)==100 && write(f,b,64)<0 && errno==EAGAIN);
    CHECK(write(f,a,28)==28 && write(f,b,1)<0 && errno==EAGAIN);
    puts("TC10 PASS EAGAIN empty/short/full");
    struct sigaction sa={.sa_handler=signal_handler};
    CHECK(!sigaction(SIGUSR1,&sa,NULL));
    pending(1); CHECK(!pthread_kill(thread,SIGUSR1)); finish(-1); CHECK(err==EINTR);
    CHECK(read(f,out,128)==128);
    pending(0); CHECK(!pthread_kill(thread,SIGUSR1)); finish(-1); CHECK(err==EINTR);
    puts("TC11 PASS EINTR write/read");
    long page=sysconf(_SC_PAGESIZE);
    char *p=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    CHECK(p!=MAP_FAILED && !mprotect(p+page,page,PROT_NONE));
    CHECK(write(f,"ABCDEFGH",8)==8);
    CHECK(write(f,p+page-4,8)<0 && errno==EFAULT);
    CHECK(read(f,p+page-4,8)<0 && errno==EFAULT);
    CHECK(read(f,out,128)==8 && !memcmp(out,"ABCDEFGH",8));
    puts("TC12 PASS EFAULT twice, ABCDEFGH intact");
    CHECK(ready()==POLLOUT); pending(3); CHECK(write(f,a,1)==1); finish(1);
    CHECK(ready()==(POLLIN|POLLOUT) && write(f,a,127)==127 && ready()==POLLIN);
    pending(4); CHECK(read(f,out,1)==1); finish(1);
    puts("TC13 PASS OUT/BOTH/IN, both wakeups");
    return 0;
}
