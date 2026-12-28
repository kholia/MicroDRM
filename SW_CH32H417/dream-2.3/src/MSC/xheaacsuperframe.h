#ifndef XHEAACSUPERFRAME_H
#define XHEAACSUPERFRAME_H

#include "audiosuperframe.h"
#include "frameborderdescription.h"
#include <deque>

class XHEAACSuperFrame: public AudioSuperFrame
{
public:
    XHEAACSuperFrame();
    void init(const CAudioParam& audioParam, unsigned frameSize);
    void reset();
    virtual bool parse(CVectorEx<_BINARY>& asf);
    virtual unsigned getNumFrames() { return audioFrame.size(); }
    virtual unsigned getSuperFrameDurationMilliseconds();
    virtual void getFrame(std::vector<uint8_t>& frame, uint8_t& crc, unsigned i);
private:
    bool invalidate(unsigned reason = 4);

    unsigned numChannels;
    unsigned superFrameSize;
    deque<uint8_t> payload;
    bool haveFrameStart;
    std::vector<unsigned> borders;
};

#endif // XHEAACSUPERFRAME_H
