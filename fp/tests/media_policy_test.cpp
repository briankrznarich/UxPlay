// SPDX-License-Identifier: GPL-3.0-or-later
#include "../media_policy.h"
#include "../audio.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <vector>
using namespace fleetpost;
int main() {
    FrameSchedule s;
    double now = 100;
    for (int i=0; i<300; ++i) {
        now += s.wait(now,30); s.accept(now,30); now += .005;
    }
    assert(std::abs(now - (100 + 299.0/30 + .005)) < .000001);
    s = {}; s.accept(0,1); assert(s.wait(.1,30)==0); s.accept(.1,30);
    assert(s.wait(.101,30) > .03);
    assert(s.wait(10,30)==0); s.accept(10,30); assert(s.wait(10,30) > .033);
    Activity a; a.burstFor(0,3); a.burstFor(2,3); assert(a.busy(4.9)); assert(!a.busy(5));
    a.audioDelivered(8,true,.01); assert(a.busy(8.1));
    a.audioDelivered(8.1,false,.01); assert(!a.busy(8.2));
    VideoFlow f;
    // A healthy 150ms Internet path sustains 30fps rather than a 2-frame ceiling.
    std::vector<std::pair<int,double>> acks;
    int id=0;
    for (int i=0; i<300; ++i) {
        now=i/30.0;
        while (!acks.empty() && acks.front().second<=now+.000001) {
            f.ack(acks.front().first,now); acks.erase(acks.begin());
        }
        assert(f.permit(now,40000,30)); f.sent(++id,40000,now);
        acks.push_back({id,now+.15});
    }
    assert(f.slowdown==1); assert(f.flights.size()>2);
    assert(!f.ack(id+100,now));
    // No ACKs: bound both memory and the probe rate, then recover with a cumulative ACK.
    f.reset(); int emitted=0;
    for (int i=0;i<300;++i) {
        now=i/30.0;
        if (f.permit(now,40000,30)) { f.sent(++emitted,40000,now); }
        assert(f.inFlightBytes<=12*1024*1024);
    }
    assert(emitted<35); assert(f.ack(emitted,10)); assert(f.inFlightBytes==0);
    // Queue growth slows production; ordinary propagation delay alone does not.
    f.reset(); f.sent(1,40000,0); assert(f.ack(1,.15));
    for (int i=2;i<30;++i) { now=i*.3; f.sent(i,40000,now); assert(f.ack(i,now+.6)); }
    assert(f.slowdown>1);
    double backedOff=f.slowdown;
    for (int i=30;i<100;++i) { now=i*.3; f.sent(i,40000,now); assert(f.ack(i,now+.15)); }
    assert(f.slowdown<backedOff);
    f.reset(); f.sent(1,100,0); f.sent(2,100,.01);
    assert(f.ack(2,.16)); assert(!f.ack(1,.17)); assert(f.inFlightBytes==0);
    Fingerprint base{}; auto small=base; small[100]=255;
    assert(minorChange(base,small));
    auto large=base; for (int i=0;i<100;++i) large[i]=16;
    assert(!minorChange(base,large));
    // Accumulation is measured against the last sent baseline, not the prior candidate.
    auto gradual=base; for(int i=0;i<100;++i) gradual[i]=4;
    assert(minorChange(base,gradual)); for(int i=0;i<100;++i) gradual[i]=8;
    assert(!minorChange(base,gradual));
    // Packed RGB and planar/interleaved luma yield the same neutral grid.
    std::vector<unsigned char> rgb(96*96*4,128), yuv(96*96*2,128);
    assert(sampleRGB(rgb.data(),rgb.data()+1,rgb.data()+2,96,96,{384,384,384},{4,4,4}) ==
           sampleLuma(yuv.data(),96,96,192,2));
    AudioStream audio; audio.available=true; audio.configure({{"silence","include"}},true);
    std::vector<unsigned char> pcm(1764,0); AudioStream::Packet packet;
    audio.capture(pcm.data(),pcm.size()); assert(audio.take(packet)); assert(!packet.audible);
    for(size_t i=0;i<pcm.size();i+=2) { pcm[i]=0; pcm[i+1]=16; }
    audio.capture(pcm.data(),pcm.size()); assert(audio.take(packet)); assert(packet.audible);
    // Stereo cancellation and PCM8 quantization count as delivered silence.
    audio.configure({{"encoding","PCM16-44100-1ch"}},true);
    for(size_t i=0;i<pcm.size();i+=4) { pcm[i]=0; pcm[i+1]=16; pcm[i+2]=0; pcm[i+3]=240; }
    audio.capture(pcm.data(),pcm.size()); assert(audio.take(packet)); assert(!packet.audible);
    audio.configure({{"encoding","PCM8-44100-1ch"}},true);
    for(size_t i=0;i<pcm.size();i+=2) { pcm[i]=1; pcm[i+1]=0; }
    audio.capture(pcm.data(),pcm.size()); assert(audio.take(packet)); assert(!packet.audible);
    audio.stop(); assert(!audio.take(packet));
    std::vector<unsigned char> image(1080*1920,128);
    auto begin=std::chrono::steady_clock::now(); unsigned checksum=0;
    for(int i=0;i<10000;++i) { image[i%image.size()]=i%256; auto fp=sampleLuma(image.data(),1080,1920,1080,1); checksum+=fp[i%fp.size()]; }
    double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count()/10000;
    printf("media policy tests passed; sampled luma grid %.2f us/frame (checksum %u)\n",us,checksum);
}
