/*
  ==============================================================================

   This file is part of the JUCE framework.
   Copyright (c) Raw Material Software Limited

   JUCE is an open source framework subject to commercial or open source
   licensing.

   By downloading, installing, or using the JUCE framework, or combining the
   JUCE framework with any other source code, object code, content or any other
   copyrightable work, you agree to the terms of the JUCE End User Licence
   Agreement, and all incorporated terms including the JUCE Privacy Policy and
   the JUCE Website Terms of Service, as applicable, which will bind you. If you
   do not agree to the terms of these agreements, we will not license the JUCE
   framework to you, and you must discontinue the installation or download
   process and cease use of the JUCE framework.

   JUCE End User Licence Agreement: https://juce.com/legal/juce-9-licence/
   JUCE Privacy Policy: https://juce.com/juce-privacy-policy
   JUCE Website Terms of Service: https://juce.com/juce-website-terms-of-service/

   Or:

   You may also use this code under the terms of the AGPLv3:
   https://www.gnu.org/licenses/agpl-3.0.en.html

   THE JUCE FRAMEWORK IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL
   WARRANTIES, WHETHER EXPRESSED OR IMPLIED, INCLUDING WARRANTY OF
   MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE, ARE DISCLAIMED.

  ==============================================================================
*/

namespace juce
{

struct AudioThumbnail::MinMaxValue
{
    MinMaxValue() noexcept
    {
        values[0] = 0;
        values[1] = 0;
    }

    inline void set (const int8 newMin, const int8 newMax) noexcept
    {
        values[0] = newMin;
        values[1] = newMax;
    }

    inline int8 getMinValue() const noexcept        { return values[0]; }
    inline int8 getMaxValue() const noexcept        { return values[1]; }

    inline void setFloat (Range<float> newRange) noexcept
    {
        // Workaround for an ndk armeabi compiler bug which crashes on signed saturation
       #if JUCE_ANDROID
        Range<float> limitedRange (jlimit (-1.0f, 1.0f, newRange.getStart()),
                                   jlimit (-1.0f, 1.0f, newRange.getEnd()));
        values[0] = (int8) (limitedRange.getStart() * 127.0f);
        values[1] = (int8) (limitedRange.getEnd()   * 127.0f);
       #else
        values[0] = (int8) jlimit (-128, 127, roundToInt (newRange.getStart() * 127.0f));
        values[1] = (int8) jlimit (-128, 127, roundToInt (newRange.getEnd()   * 127.0f));
       #endif

        if (values[0] == values[1])
        {
            if (values[1] == 127)
                values[0]--;
            else
                values[1]++;
        }
    }

    inline bool isNonZero() const noexcept
    {
        return values[1] > values[0];
    }

    inline int getPeak() const noexcept
    {
        return jmax (std::abs ((int) values[0]),
                     std::abs ((int) values[1]));
    }

    // Writes one point for every samplesPerPoint samples, the last covering what remains.
    static void fromSamples (const float* samples, int numSamples, int samplesPerPoint, MinMaxValue* dest) noexcept
    {
        for (int start = 0; start < numSamples; start += samplesPerPoint)
            (dest++)->setFloat (FloatVectorOperations::findMinAndMax (samples + start, jmin (samplesPerPoint, numSamples - start)));
    }

private:
    int8 values[2];
};


//==============================================================================
template <typename T>
class AudioBufferReader final : public AudioFormatReader
{
public:
    AudioBufferReader (const AudioBuffer<T>* bufferIn, double rate)
        : AudioFormatReader (nullptr, "AudioBuffer"), buffer (bufferIn)
    {
        sampleRate = rate;
        bitsPerSample = 32;
        lengthInSamples = buffer->getNumSamples();
        numChannels = (unsigned int) buffer->getNumChannels();
        usesFloatingPointData = std::is_floating_point_v<T>;
    }

    bool readSamples (int* const* destChannels,
                      int numDestChannels,
                      int startOffsetInDestBuffer,
                      int64 startSampleInFile,
                      int numSamples) override
    {
        clearSamplesBeyondAvailableLength (destChannels, numDestChannels, startOffsetInDestBuffer,
                                           startSampleInFile, numSamples, lengthInSamples);

        const auto numAvailableSamples = (int) ((int64) buffer->getNumSamples() - startSampleInFile);
        const auto numSamplesToCopy = std::clamp (numAvailableSamples, 0, numSamples);

        if (numSamplesToCopy == 0)
            return true;

        for (int i = 0; i < numDestChannels; ++i)
        {
            if (void* targetChannel = destChannels[i])
            {
                const auto dest = DestType (targetChannel) + startOffsetInDestBuffer;

                if (i < buffer->getNumChannels())
                    dest.convertSamples (SourceType (buffer->getReadPointer (i) + startSampleInFile), numSamplesToCopy);
                else
                    dest.clearSamples (numSamples);
            }
        }

        return true;
    }

private:
    using SourceNumericalType =
        std::conditional_t<std::is_same_v<T, int>, AudioData::Int32,
                           std::conditional_t<std::is_same_v<T, float>, AudioData::Float32, void>>;

    using DestinationNumericalType = std::conditional_t<std::is_floating_point_v<T>, AudioData::Float32, AudioData::Int32>;

    using DestType   = AudioData::Pointer<DestinationNumericalType, AudioData::LittleEndian, AudioData::NonInterleaved, AudioData::NonConst>;
    using SourceType = AudioData::Pointer<SourceNumericalType,      AudioData::LittleEndian, AudioData::NonInterleaved, AudioData::Const>;

    const AudioBuffer<T>* buffer;
};

//==============================================================================
class AudioThumbnail::ThumbData
{
public:
    ThumbData (int numThumbSamples)
    {
        ensureSize (numThumbSamples);
    }

    inline MinMaxValue* getData (int thumbSampleIndex) noexcept
    {
        jassert (thumbSampleIndex < data.size());
        return data.getRawDataPointer() + thumbSampleIndex;
    }

    int getSize() const noexcept
    {
        return data.size();
    }

    void getMinMax (int startSample, int endSample, MinMaxValue& result) const noexcept
    {
        if (startSample >= 0)
        {
            endSample = jmin (endSample, data.size() - 1);

            int8 mx = -128;
            int8 mn = 127;

            while (startSample <= endSample)
            {
                auto& v = data.getReference (startSample);

                if (v.getMinValue() < mn)  mn = v.getMinValue();
                if (v.getMaxValue() > mx)  mx = v.getMaxValue();

                ++startSample;
            }

            if (mn <= mx)
            {
                result.set (mn, mx);
                return;
            }
        }

        result.set (1, 0);
    }

    void write (const MinMaxValue* values, int startIndex, int numValues)
    {
        resetPeak();

        if (startIndex + numValues > data.size())
            ensureSize (startIndex + numValues);

        auto* dest = getData (startIndex);

        for (int i = 0; i < numValues; ++i)
            dest[i] = values[i];
    }

    void resetPeak() noexcept
    {
        peakLevel = -1;
    }

    int getPeak() noexcept
    {
        if (peakLevel < 0)
        {
            for (auto& s : data)
            {
                auto peak = s.getPeak();

                if (peak > peakLevel)
                    peakLevel = peak;
            }
        }

        return peakLevel;
    }

private:
    Array<MinMaxValue> data;
    int peakLevel = -1;

    void ensureSize (int thumbSamples)
    {
        auto extraNeeded = thumbSamples - data.size();

        if (extraNeeded > 0)
            data.insertMultiple (-1, MinMaxValue(), extraNeeded);
    }
};

//==============================================================================
// Reads a thumbnail's source on the cache's thread: it builds the stored points, then fills the
// finer points its close views ask for. Two close views drawing one thumbnail would re-post each
// other's windows forever; Rock Buddy draws each thumbnail once.
class AudioThumbnail::LevelDataSource final : public TimeSliceClient
{
public:
    LevelDataSource (AudioThumbnail& thumb, AudioFormatReader* newReader, int64 hash)
        : hashCode (hash), owner (thumb), reader (newReader)
    {
    }

    LevelDataSource (AudioThumbnail& thumb, InputSource* src)
        : hashCode (src->hashCode()), owner (thumb), source (src)
    {
    }

    ~LevelDataSource() override
    {
        // A fill in progress stops after its chunk, and the removal waits for it.
        {
            const ScopedLock sl (owner.lock);
            stopping = true;
        }

        owner.cache.getTimeSliceThread().removeTimeSliceClient (this);
    }

    enum { timeBeforeDeletingReader = 3000 };
    static constexpr double sliceMilliseconds = 10.0;
    static constexpr int idleMilliseconds = 50;

    // The frames a fill reads at once: a multiple of every detail resolution, which is a power of
    // two no larger than this.
    static constexpr int detailChunkSamples = 65536;

    // A range of the source at a detail resolution. start is a multiple of samplesPerPoint, and
    // end is no later than the source's end.
    struct DetailSpan
    {
        int64 start = 0, end = 0;
        int samplesPerPoint = 0;
    };

    // Points a view draws: one ThumbData a channel at samplesPerPoint, whose first point is the
    // source's point firstPoint.
    struct Points
    {
        const OwnedArray<ThumbData>* channels;
        int samplesPerPoint;
        int firstPoint;
    };

    void initialise (int64 samplesFinished)
    {
        const ScopedLock sl (readerLock);

        numSamplesFinished = samplesFinished;

        createReader();

        if (reader != nullptr)
        {
            lengthInSamples = reader->lengthInSamples;
            numChannels = reader->numChannels;
            sampleRate = reader->sampleRate;

            if (lengthInSamples <= 0 || isFullyLoaded())
                reader.reset();
            else
                owner.cache.getTimeSliceThread().addTimeSliceClient (this);
        }
    }

    // Whether the span holds the range [from, to), clipped to the source. The caller holds
    // owner.lock.
    bool covers (const DetailSpan& span, int64 from, int64 to) const noexcept
    {
        return span.start <= jmax ((int64) 0, from)
            && jmin (lengthInSamples, to) <= span.end;
    }

    // The filled detail when it holds [from, to), at whatever resolution it was filled, or nothing:
    // a view that has just zoomed draws the detail around the view it left until its own is filled.
    // The caller holds owner.lock.
    std::optional<Points> detailFor (int64 from, int64 to) const noexcept
    {
        if (filled.samplesPerPoint <= 0 || ! covers (filled, from, to))
            return {};

        return Points { &detail, filled.samplesPerPoint, (int) (filled.start / filled.samplesPerPoint) };
    }

    // Asks the cache's thread for detail around [from, to) at samplesPerPoint: the range and one
    // span of it each side, unless the window last asked for is at that resolution and holds the
    // range and half a span each side. Only the latest window asked for is filled. The caller holds
    // owner.lock.
    void want (int64 from, int64 to, int samplesPerPoint)
    {
        const auto span = to - from;

        if (wanted.samplesPerPoint == samplesPerPoint && covers (wanted, from - span / 2, to + span / 2))
            return;

        wanted = { (jmax ((int64) 0, from - span) / samplesPerPoint) * samplesPerPoint,
                   jmin (lengthInSamples, to + span),
                   samplesPerPoint };
        detailPending = true;
        owner.cache.getTimeSliceThread().addTimeSliceClient (this);
    }

    void releaseResources()
    {
        const ScopedLock sl (readerLock);
        reader.reset();
    }

    // Never negative: the thread drops a client that returns a negative value after its slice,
    // which would lose a window asked for during it.
    int useTimeSlice() override
    {
        if (fillDetail())
            return 0;

        if (isFullyLoaded())
        {
            if (reader != nullptr && source != nullptr
                 && Time::getMillisecondCounter() > lastReaderUseTime + timeBeforeDeletingReader)
                releaseResources();

            return idleMilliseconds;
        }

        // Reads blocks for up to a slice's worth of time, so the thread's pause between rounds is
        // paid once per slice rather than once per block.
        const auto sliceEnd = Time::getMillisecondCounterHiRes() + sliceMilliseconds;
        bool justFinished = false;

        for (;;)
        {
            {
                const ScopedLock sl (readerLock);
                createReader();

                if (reader == nullptr)
                    break;

                if (readNextBlock())
                {
                    justFinished = true;
                    break;
                }
            }

            {
                const ScopedLock sl (owner.lock);

                if (stopping)
                    return idleMilliseconds;
            }

            if (Time::getMillisecondCounterHiRes() >= sliceEnd)
                return 0;
        }

        if (justFinished)
            owner.cache.storeThumb (owner, hashCode);

        return idleMilliseconds;
    }

    bool isFullyLoaded() const noexcept
    {
        return numSamplesFinished >= lengthInSamples;
    }

    inline int sampleToThumbSample (const int64 originalSample) const noexcept
    {
        return (int) (originalSample / owner.samplesPerThumbSample);
    }

    int64 lengthInSamples = 0, numSamplesFinished = 0;
    double sampleRate = 0;
    unsigned int numChannels = 0;
    int64 hashCode = 0;

private:
    AudioThumbnail& owner;
    std::unique_ptr<InputSource> source;
    std::unique_ptr<AudioFormatReader> reader;
    CriticalSection readerLock;
    std::atomic<uint32> lastReaderUseTime { 0 };

    // Storage for one block, kept between blocks so that reading allocates once.
    AudioBuffer<float> blockSamples;

    // The detail state, guarded by owner.lock: the window a paint last asked for, whether the
    // thread has yet to take it, the span the detail holds, one ThumbData a channel whose point i
    // covers [filled.start + i * filled.samplesPerPoint, + samplesPerPoint), and whether the source
    // is being destroyed.
    DetailSpan wanted;
    bool detailPending = false;
    DetailSpan filled;
    OwnedArray<ThumbData> detail;
    bool stopping = false;

    // Fills the pending window, if there is one, in chunks. At every chunk boundary, the first
    // included, the fill is abandoned when the source is being destroyed or a newer window is
    // asked for. Returns whether a window was taken.
    bool fillDetail();

    void createReader()
    {
        if (reader == nullptr && source != nullptr)
            if (auto* audioFileStream = source->createInputStream())
                reader.reset (owner.formatManagerToUse.createReaderFor (std::unique_ptr<InputStream> (audioFileStream)));
    }

    bool readNextBlock()
    {
        jassert (reader != nullptr);

        if (! isFullyLoaded())
        {
            auto numToDo = (int) jmin (256 * (int64) owner.samplesPerThumbSample, lengthInSamples - numSamplesFinished);

            if (numToDo > 0)
            {
                auto startSample = numSamplesFinished;

                auto firstThumbIndex = sampleToThumbSample (startSample);
                auto lastThumbIndex  = sampleToThumbSample (startSample + numToDo);
                auto numThumbSamps = lastThumbIndex - firstThumbIndex;
                const auto blockStart = (int64) firstThumbIndex * owner.samplesPerThumbSample;
                const auto numSamplesToRead = numThumbSamps * owner.samplesPerThumbSample;

                // The block is read with one call and added as a recording's block is.
                blockSamples.setSize ((int) numChannels, numSamplesToRead, false, false, true);
                reader->read (blockSamples.getArrayOfWritePointers(), (int) numChannels, blockStart, numSamplesToRead);

                {
                    const ScopedUnlock su (readerLock);
                    owner.addBlock (blockStart, blockSamples, 0, numSamplesToRead);
                }

                numSamplesFinished += numToDo;
                lastReaderUseTime = Time::getMillisecondCounter();
            }
        }

        return isFullyLoaded();
    }
};

//==============================================================================
class AudioThumbnail::CachedWindow
{
public:
    CachedWindow() {}

    void invalidate()
    {
        cacheNeedsRefilling = true;
    }

    void drawChannel (Graphics& g, const Rectangle<int>& area,
                      const double startTime, const double endTime,
                      const int channelNum, const float verticalZoomFactor,
                      const double rate, const int numChans, const int sampsPerThumbSample,
                      LevelDataSource* levelData, const OwnedArray<ThumbData>& chans)
    {
        if (refillCache (area.getWidth(), startTime, endTime, rate,
                         numChans, sampsPerThumbSample, levelData, chans)
             && isPositiveAndBelow (channelNum, numChannelsCached))
        {
            auto clip = g.getClipBounds().getIntersection (area.withWidth (jmin (numSamplesCached, area.getWidth())));

            if (! clip.isEmpty())
            {
                auto topY = (float) area.getY();
                auto bottomY = (float) area.getBottom();
                auto midY = (topY + bottomY) * 0.5f;
                auto vscale = verticalZoomFactor * (bottomY - topY) / 256.0f;

                auto* cacheData = getData (channelNum, clip.getX() - area.getX());

                RectangleList<float> waveform;
                waveform.ensureStorageAllocated (clip.getWidth());

                auto x = (float) clip.getX();

                for (int w = clip.getWidth(); --w >= 0;)
                {
                    if (cacheData->isNonZero())
                    {
                        auto top    = jmax (midY - cacheData->getMaxValue() * vscale - 0.3f, topY);
                        auto bottom = jmin (midY - cacheData->getMinValue() * vscale + 0.3f, bottomY);

                        waveform.addWithoutMerging (Rectangle<float> (x, top, 1.0f, bottom - top));
                    }

                    x += 1.0f;
                    ++cacheData;
                }

                g.fillRectList (waveform);
            }
        }
    }

private:
    Array<MinMaxValue> data;
    double cachedStart = 0, cachedTimePerPixel = 0;
    int numChannelsCached = 0, numSamplesCached = 0;
    bool cacheNeedsRefilling = true;

    bool refillCache (int numSamples, double startTime, double endTime,
                      double rate, int numChans, int sampsPerThumbSample,
                      LevelDataSource* levelData, const OwnedArray<ThumbData>& chans)
    {
        auto timePerPixel = (endTime - startTime) / numSamples;

        if (numSamples <= 0 || timePerPixel <= 0.0 || rate <= 0)
        {
            invalidate();
            return false;
        }

        if (numSamples == numSamplesCached
             && numChannelsCached == numChans
             && approximatelyEqual (startTime, cachedStart)
             && approximatelyEqual (timePerPixel, cachedTimePerPixel)
             && ! cacheNeedsRefilling)
        {
            return ! cacheNeedsRefilling;
        }

        numSamplesCached = numSamples;
        numChannelsCached = numChans;
        cachedStart = startTime;
        cachedTimePerPixel = timePerPixel;
        cacheNeedsRefilling = false;

        ensureSize (numSamples);

        // A view finer than the stored points draws any detail the cache's thread filled that covers
        // it, or the stored points until there is some, and asks for detail around itself.
        LevelDataSource::Points points { &chans, sampsPerThumbSample, 0 };

        if (timePerPixel * rate <= sampsPerThumbSample && levelData != nullptr)
        {
            const auto from = roundToInt (startTime * rate);
            const auto to = roundToInt (endTime * rate);
            const auto detailSamplesPerPoint = nextPowerOfTwo (jmax (1, (int) (timePerPixel * rate / 4.0)) + 1) / 2;

            if (const auto detail = levelData->detailFor (from, to))
                points = *detail;

            levelData->want (from, to, detailSamplesPerPoint);
        }

        fillFromPoints (points, rate);

        return true;
    }

    // Fills each column from the points, a column taking every point its time range touches.
    void fillFromPoints (const LevelDataSource::Points& points, double rate)
    {
        jassert (points.channels->size() == numChannelsCached);

        const auto timeToPointFactor = rate / (double) points.samplesPerPoint;
        const auto firstPoint = points.firstPoint;

        for (int channelNum = 0; channelNum < numChannelsCached; ++channelNum)
        {
            const ThumbData* channelData = points.channels->getUnchecked (channelNum);
            MinMaxValue* cacheData = getData (channelNum, 0);

            auto startTime = cachedStart;
            auto point = roundToInt (startTime * timeToPointFactor) - firstPoint;

            for (int i = numSamplesCached; --i >= 0;)
            {
                auto nextPoint = roundToInt ((startTime + cachedTimePerPixel) * timeToPointFactor) - firstPoint;

                channelData->getMinMax (point, nextPoint, *cacheData);

                ++cacheData;
                startTime += cachedTimePerPixel;
                point = nextPoint;
            }
        }
    }

    MinMaxValue* getData (const int channelNum, const int cacheIndex) noexcept
    {
        jassert (isPositiveAndBelow (channelNum, numChannelsCached) && isPositiveAndBelow (cacheIndex, data.size()));

        return data.getRawDataPointer() + channelNum * numSamplesCached
                                        + cacheIndex;
    }

    void ensureSize (const int numSamples)
    {
        auto itemsRequired = numSamples * numChannelsCached;

        if (data.size() < itemsRequired)
            data.insertMultiple (-1, MinMaxValue(), itemsRequired - data.size());
    }
};

//==============================================================================
bool AudioThumbnail::LevelDataSource::fillDetail()
{
    DetailSpan span;

    {
        const ScopedLock sl (owner.lock);

        if (stopping || ! detailPending)
            return false;

        span = wanted;
        detailPending = false;
    }

    const auto samplesPerPoint = span.samplesPerPoint;
    const auto numPoints = (int) jmax ((int64) 0, (span.end - span.start + samplesPerPoint - 1) / samplesPerPoint);
    OwnedArray<ThumbData> points;

    for (unsigned int chan = 0; chan < numChannels; ++chan)
        points.add (new ThumbData (numPoints));

    for (auto chunkStart = span.start;; chunkStart += detailChunkSamples)
    {
        {
            const ScopedLock sl (owner.lock);

            if (stopping || detailPending)
                return true;

            if (chunkStart >= span.end)
            {
                filled = span;
                detail.swapWith (points);
                owner.window->invalidate();
                break;
            }
        }

        const auto numSamples = (int) jmin ((int64) detailChunkSamples, span.end - chunkStart);

        {
            const ScopedLock sl (readerLock);
            createReader();

            if (reader == nullptr)
                return true;

            blockSamples.setSize ((int) numChannels, numSamples, false, false, true);
            reader->read (blockSamples.getArrayOfWritePointers(), (int) numChannels, chunkStart, numSamples);
            lastReaderUseTime = Time::getMillisecondCounter();
        }

        const auto firstPoint = (int) ((chunkStart - span.start) / samplesPerPoint);

        for (int chan = 0; chan < points.size(); ++chan)
            MinMaxValue::fromSamples (blockSamples.getReadPointer (chan), numSamples, samplesPerPoint,
                                      points.getUnchecked (chan)->getData (firstPoint));
    }

    owner.sendChangeMessage();
    return true;
}

//==============================================================================
AudioThumbnail::AudioThumbnail (const int originalSamplesPerThumbnailSample,
                                AudioFormatManager& formatManager,
                                AudioThumbnailCache& cacheToUse)
    : formatManagerToUse (formatManager),
      cache (cacheToUse),
      window (new CachedWindow()),
      samplesPerThumbSample (originalSamplesPerThumbnailSample)
{
}

AudioThumbnail::~AudioThumbnail()
{
    clear();
}

void AudioThumbnail::clear()
{
    source.reset();
    const ScopedLock sl (lock);
    clearChannelData();
}

void AudioThumbnail::clearChannelData()
{
    window->invalidate();
    channels.clear();
    totalSamples = numSamplesFinished = 0;
    numChannels = 0;
    sampleRate = 0;

    sendChangeMessage();
}

void AudioThumbnail::reset (int newNumChannels, double newSampleRate, int64 totalSamplesInSource)
{
    clear();

    const ScopedLock sl (lock);
    numChannels = newNumChannels;
    sampleRate = newSampleRate;
    totalSamples = totalSamplesInSource;

    createChannels (1 + (int) (totalSamplesInSource / samplesPerThumbSample));
}

void AudioThumbnail::createChannels (const int length)
{
    while (channels.size() < numChannels)
        channels.add (new ThumbData (length));
}

//==============================================================================
bool AudioThumbnail::loadFrom (InputStream& rawInput)
{
    BufferedInputStream input (rawInput, 4096);

    if (input.readByte() != 'j' || input.readByte() != 'a' || input.readByte() != 't' || input.readByte() != 'm')
        return false;

    // The header and the points are read before anything is committed, so a file cut short leaves
    // the thumbnail cleared.
    const int32 newSamplesPerThumbSample = input.readInt();
    const int64 newTotalSamples = input.readInt64();       // Total number of source samples.
    const int64 newNumSamplesFinished = input.readInt64(); // Number of valid source samples that have been read into the thumbnail.
    const int32 numThumbnailSamples = input.readInt();     // Number of samples in the thumbnail data.
    const int32 newNumChannels = input.readInt();          // Number of audio channels.
    const int32 newSampleRate = input.readInt();           // Source sample rate.
    input.skipNextBytes (16);                              // (reserved)

    // The points are stored interleaved by channel, a minimum and a maximum byte each, and are read
    // in one block.
    const auto numValues = numThumbnailSamples > 0 && newNumChannels > 0
                               ? (size_t) numThumbnailSamples * (size_t) newNumChannels
                               : (size_t) 0;
    const auto numBytes = (int) (numValues * 2);
    HeapBlock<int8> values (numBytes);
    const auto complete = input.read (values, numBytes) == numBytes;

    const ScopedLock sl (lock);
    clearChannelData();

    if (! complete)
        return false;

    samplesPerThumbSample = newSamplesPerThumbSample;
    totalSamples = newTotalSamples;
    numSamplesFinished = newNumSamplesFinished;
    numChannels = newNumChannels;
    sampleRate = newSampleRate;

    createChannels (numThumbnailSamples);

    const auto* value = values.get();

    for (int i = 0; i < numThumbnailSamples; ++i)
    {
        for (int chan = 0; chan < numChannels; ++chan)
        {
            channels.getUnchecked (chan)->getData (i)->set (value[0], value[1]);
            value += 2;
        }
    }

    return true;
}

void AudioThumbnail::saveTo (OutputStream& output) const
{
    // The header and the points are copied under the lock and written outside it, in two writes.
    MemoryOutputStream header;
    HeapBlock<int8> values;
    size_t numValues = 0;

    {
        const ScopedLock sl (lock);

        const int numThumbnailSamples = channels.size() == 0 ? 0 : channels.getUnchecked (0)->getSize();

        header.write ("jatm", 4);
        header.writeInt (samplesPerThumbSample);
        header.writeInt64 (totalSamples);
        header.writeInt64 (numSamplesFinished);
        header.writeInt (numThumbnailSamples);
        header.writeInt (numChannels);
        header.writeInt ((int) sampleRate);
        header.writeInt64 (0);
        header.writeInt64 (0);

        numValues = (size_t) numThumbnailSamples * (size_t) jmax (0, numChannels);
        values.malloc (numValues * 2);
        auto* value = values.get();

        for (int i = 0; i < numThumbnailSamples; ++i)
        {
            for (int chan = 0; chan < numChannels; ++chan)
            {
                const auto* point = channels.getUnchecked (chan)->getData (i);
                *value++ = point->getMinValue();
                *value++ = point->getMaxValue();
            }
        }
    }

    output.write (header.getData(), header.getDataSize());
    output.write (values, numValues * 2);
}

//==============================================================================
bool AudioThumbnail::setDataSource (LevelDataSource* newSource)
{
    JUCE_ASSERT_MESSAGE_MANAGER_IS_LOCKED

    numSamplesFinished = 0;
    auto wasSuccessful = [&] { return sampleRate > 0 && totalSamples > 0; };

    if (cache.loadThumb (*this, newSource->hashCode) && isFullyLoaded())
    {
        source.reset (newSource); // (make sure this isn't done before loadThumb is called)

        source->lengthInSamples = totalSamples;
        source->sampleRate = sampleRate;
        source->numChannels = (unsigned int) numChannels;
        source->numSamplesFinished = source->lengthInSamples;

        return wasSuccessful();
    }

    source.reset (newSource);

    const ScopedLock sl (lock);
    source->initialise (numSamplesFinished);

    totalSamples = source->lengthInSamples;
    sampleRate = source->sampleRate;
    numChannels = (int32) source->numChannels;

    createChannels (1 + (int) (totalSamples / samplesPerThumbSample));

    return wasSuccessful();
}

bool AudioThumbnail::setSource (InputSource* const newSource)
{
    clear();

    return newSource != nullptr && setDataSource (new LevelDataSource (*this, newSource));
}

void AudioThumbnail::setReader (AudioFormatReader* newReader, int64 hash)
{
    clear();

    if (newReader != nullptr)
        setDataSource (new LevelDataSource (*this, newReader, hash));
}

void AudioThumbnail::setSource (const AudioBuffer<float>* newSource, double rate, int64 hash)
{
    setReader (new AudioBufferReader<float> (newSource, rate), hash);
}

void AudioThumbnail::setSource (const AudioBuffer<int>* newSource, double rate, int64 hash)
{
    setReader (new AudioBufferReader<int> (newSource, rate), hash);
}

int64 AudioThumbnail::getHashCode() const
{
    return source == nullptr ? 0 : source->hashCode;
}

void AudioThumbnail::addBlock (int64 startSample, const AudioBuffer<float>& incoming,
                               int startOffsetInBuffer, int numSamples)
{
    jassert (startSample >= 0
              && startOffsetInBuffer >= 0
              && startOffsetInBuffer + numSamples <= incoming.getNumSamples());

    auto firstThumbIndex = (int) (startSample / samplesPerThumbSample);
    auto lastThumbIndex  = (int) ((startSample + numSamples + (samplesPerThumbSample - 1)) / samplesPerThumbSample);
    auto numToDo = lastThumbIndex - firstThumbIndex;

    if (numToDo > 0)
    {
        auto numChans = jmin (channels.size(), incoming.getNumChannels());

        // A block that starts between points can span one point more than its samples fill; that
        // point is left clear.
        const HeapBlock<MinMaxValue> thumbData (numToDo * numChans, true);
        const HeapBlock<MinMaxValue*> thumbChannels (numChans);

        for (int chan = 0; chan < numChans; ++chan)
        {
            auto* dest = thumbData + numToDo * chan;
            thumbChannels [chan] = dest;
            MinMaxValue::fromSamples (incoming.getReadPointer (chan, startOffsetInBuffer), numSamples, samplesPerThumbSample, dest);
        }

        setLevels (thumbChannels, firstThumbIndex, numChans, numToDo);
    }
}

void AudioThumbnail::setLevels (const MinMaxValue* const* values, int thumbIndex, int numChans, int numValues)
{
    const ScopedLock sl (lock);

    for (int i = jmin (numChans, channels.size()); --i >= 0;)
        channels.getUnchecked (i)->write (values[i], thumbIndex, numValues);

    auto start = thumbIndex * (int64) samplesPerThumbSample;
    auto end   = (thumbIndex + numValues) * (int64) samplesPerThumbSample;

    if (numSamplesFinished >= start && end > numSamplesFinished)
        numSamplesFinished = end;

    totalSamples = jmax (numSamplesFinished, totalSamples);
    window->invalidate();
    sendChangeMessage();
}

//==============================================================================
int AudioThumbnail::getNumChannels() const noexcept
{
    const ScopedLock sl (lock);
    return numChannels;
}

double AudioThumbnail::getTotalLength() const noexcept
{
    const ScopedLock sl (lock);
    return sampleRate > 0 ? ((double) totalSamples / sampleRate) : 0.0;
}

bool AudioThumbnail::isFullyLoaded() const noexcept
{
    const ScopedLock sl (lock);
    return numSamplesFinished >= totalSamples - samplesPerThumbSample;
}

double AudioThumbnail::getProportionComplete() const noexcept
{
    const ScopedLock sl (lock);
    return jlimit (0.0, 1.0, (double) numSamplesFinished / (double) jmax ((int64) 1, totalSamples));
}

int64 AudioThumbnail::getNumSamplesFinished() const noexcept
{
    const ScopedLock sl (lock);
    return numSamplesFinished;
}

float AudioThumbnail::getApproximatePeak() const
{
    const ScopedLock sl (lock);
    int peak = 0;

    for (auto* c : channels)
        peak = jmax (peak, c->getPeak());

    return (float) jlimit (0, 127, peak) / 127.0f;
}

void AudioThumbnail::getApproximateMinMax (double startTime, double endTime, int channelIndex,
                                           float& minValue, float& maxValue) const noexcept
{
    const ScopedLock sl (lock);
    MinMaxValue result;
    auto* data = channels [channelIndex];

    if (data != nullptr && sampleRate > 0)
    {
        auto firstThumbIndex = (int) ((startTime * sampleRate) / samplesPerThumbSample);
        auto lastThumbIndex  = (int) (((endTime * sampleRate) + samplesPerThumbSample - 1) / samplesPerThumbSample);

        data->getMinMax (jmax (0, firstThumbIndex), lastThumbIndex, result);
    }

    minValue = result.getMinValue() / 128.0f;
    maxValue = result.getMaxValue() / 128.0f;
}

void AudioThumbnail::drawChannel (Graphics& g, const Rectangle<int>& area, double startTime,
                                  double endTime, int channelNum, float verticalZoomFactor)
{
    const ScopedLock sl (lock);

    window->drawChannel (g, area, startTime, endTime, channelNum, verticalZoomFactor,
                         sampleRate, numChannels, samplesPerThumbSample, source.get(), channels);
}

void AudioThumbnail::drawChannels (Graphics& g, const Rectangle<int>& area, double startTimeSeconds,
                                   double endTimeSeconds, float verticalZoomFactor)
{
    for (int i = 0; i < numChannels; ++i)
    {
        auto y1 = roundToInt ((i * area.getHeight()) / numChannels);
        auto y2 = roundToInt (((i + 1) * area.getHeight()) / numChannels);

        drawChannel (g, { area.getX(), area.getY() + y1, area.getWidth(), y2 - y1 },
                     startTimeSeconds, endTimeSeconds, i, verticalZoomFactor);
    }
}

} // namespace juce
