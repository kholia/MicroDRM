/******************************************************************************\
 * Technische Universitaet Darmstadt, Institut fuer Nachrichtentechnik
 * Copyright (c) 2001
 *
 * Author(s):
 *	Volker Fischer
 *
 * Description:
 *	Audio source encoder/decoder
 *
 ******************************************************************************
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free Software
 * Foundation; either version 2 of the License, or (at your option) any later
 * version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program; if not, write to the Free Software Foundation, Inc.,
 * 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 *
\******************************************************************************/

#include "AudioSourceDecoder.h"

#include <algorithm>
#include <cstring>

#if defined(DREAM_ESP32)
# include "dream_esp32.h"
#endif

#if defined(DREAM_CH32H417) || (defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO))
# include "dream_esp32_profile.h"
#endif

#if defined(DREAM_CH32H417)
extern "C" void dream_ch32_audio_burst_probe(unsigned) __attribute__((weak));
#endif

#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
# include "esp_heap_caps.h"
# include "esp_log.h"
# include "esp_timer.h"
# include "freertos/FreeRTOS.h"
# include "freertos/idf_additions.h"
# include "freertos/queue.h"
# include "freertos/task.h"
# include <atomic>
#endif

#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
namespace {
constexpr const char* kAudioWorkerTag = "dream-audio";
constexpr configSTACK_DEPTH_TYPE kAudioInternalStackBytes = 112 * 1024;
#ifdef DREAM_ESP32_AUDIO_STACK_PSRAM
constexpr configSTACK_DEPTH_TYPE kAudioFallbackStackBytes = 112 * 1024;
#else
constexpr configSTACK_DEPTH_TYPE kAudioFallbackStackBytes = 128 * 1024;
#endif
#ifndef DREAM_ESP32_AUDIO_JOB_QUEUE_DEPTH
# define DREAM_ESP32_AUDIO_JOB_QUEUE_DEPTH 4
#endif
#ifndef DREAM_ESP32_AUDIO_RESULT_QUEUE_DEPTH
# define DREAM_ESP32_AUDIO_RESULT_QUEUE_DEPTH 4
#endif
#ifndef DREAM_ESP32_AUDIO_TASK_PRIORITY
# define DREAM_ESP32_AUDIO_TASK_PRIORITY 19
#endif
constexpr UBaseType_t kAudioJobQueueDepth =
    DREAM_ESP32_AUDIO_JOB_QUEUE_DEPTH;
constexpr UBaseType_t kAudioResultQueueDepth =
    DREAM_ESP32_AUDIO_RESULT_QUEUE_DEPTH;
constexpr UBaseType_t kAudioTaskPriority = DREAM_ESP32_AUDIO_TASK_PRIORITY;
alignas(16) static uint8_t
    gAudioJobQueueStorage[kAudioJobQueueDepth * sizeof(void*)];
alignas(16) static uint8_t
    gAudioResultQueueStorage[kAudioResultQueueDepth * sizeof(void*)];
static StaticQueue_t gAudioJobQueue;
static StaticQueue_t gAudioResultQueue;
#ifndef DREAM_ESP32_AUDIO_STACK_PSRAM
alignas(16) static StackType_t
    gAudioInternalStack[kAudioInternalStackBytes];
static StaticTask_t gAudioInternalTask;
#endif

struct AsyncAccessUnit {
    vector<uint8_t> bytes;
    uint8_t crcBits;
};

struct AsyncAudioJob {
    bool goodValues;
    vector<AsyncAccessUnit> accessUnits;
};

struct AsyncAudioResult {
    vector<int16_t> pcm;
    size_t offset = 0;
};
} // namespace

struct AudioAsyncState {
    explicit AudioAsyncState(CAudioSourceDecoder* decoder)
        : owner(decoder), queue(nullptr), results(nullptr),
          task(nullptr), taskUsesStaticStack(false), deferredResult(nullptr),
          pending(0), correctBlocks(0), submittedJobs(0),
          decodedJobs(0), goodJobs(0), accessUnits(0), producedSamples(0),
          drainedSamples(0), readySamples(0), droppedJobs(0), droppedResults(0),
          emptyResults(0), discardedTailResults(0), workerElapsedUs(0),
          codecElapsedUs(0), finishing(false), running(false) {}

    bool Start()
    {
        queue = xQueueCreateStatic(kAudioJobQueueDepth,
                                   sizeof(AsyncAudioJob*),
                                   gAudioJobQueueStorage,
                                   &gAudioJobQueue);
        if (queue == nullptr)
            return false;
        results = xQueueCreateStatic(kAudioResultQueueDepth,
                                     sizeof(AsyncAudioResult*),
                                     gAudioResultQueueStorage,
                                     &gAudioResultQueue);
        if (results == nullptr) {
            vQueueDelete(queue);
            queue = nullptr;
            return false;
        }
        running.store(true);
#ifdef DREAM_ESP32_AUDIO_STACK_PSRAM
        BaseType_t created = xTaskCreatePinnedToCoreWithCaps(
            TaskEntry, "xhe-aac", kAudioFallbackStackBytes, this,
            kAudioTaskPriority, &task, 1,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        const bool internalStack = false;
#else
        task = xTaskCreateStaticPinnedToCore(
            TaskEntry, "xhe-aac", kAudioInternalStackBytes, this,
            kAudioTaskPriority, gAudioInternalStack,
            &gAudioInternalTask, 1);
        BaseType_t created = task != nullptr ? pdPASS : pdFAIL;
        const bool internalStack = created == pdPASS;
        taskUsesStaticStack = internalStack;
        if (!internalStack) {
            ESP_LOGW(kAudioWorkerTag,
                     "112 KiB static internal worker stack unavailable; "
                     "falling back to 128 KiB PSRAM stack");
            created = xTaskCreatePinnedToCoreWithCaps(
                TaskEntry, "xhe-aac", kAudioFallbackStackBytes, this,
                kAudioTaskPriority, &task, 1,
                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        }
#endif
        if (created != pdPASS) {
            running.store(false);
            ESP_LOGE(kAudioWorkerTag,
                     "worker allocation failed: internal free=%u largest=%u "
                     "PSRAM free=%u largest=%u",
                     unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                     unsigned(heap_caps_get_largest_free_block(
                         MALLOC_CAP_INTERNAL)),
                     unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
                     unsigned(heap_caps_get_largest_free_block(
                         MALLOC_CAP_SPIRAM)));
            vQueueDelete(queue);
            vQueueDelete(results);
            queue = nullptr;
            results = nullptr;
            task = nullptr;
            return false;
        }
        ESP_LOGI(kAudioWorkerTag,
                 "core-1 xHE-AAC pipeline started priority=%u jobs=%u "
                 "results=%u stack=%u in %s",
                 unsigned(kAudioTaskPriority),
                 unsigned(kAudioJobQueueDepth),
                 unsigned(kAudioResultQueueDepth),
                 unsigned(internalStack ? kAudioInternalStackBytes
                                        : kAudioFallbackStackBytes),
                 internalStack ? "static internal RAM" : "PSRAM");
        return true;
    }

    bool Submit(AsyncAudioJob* job)
    {
        submittedJobs.fetch_add(1);
        pending.fetch_add(1);
        if (xQueueSend(queue, &job, 0) == pdTRUE)
            return true;
        pending.fetch_sub(1);
        const uint32_t dropped = droppedJobs.fetch_add(1) + 1;
        if (dropped == 1 || (dropped & 31u) == 0)
            ESP_LOGW(kAudioWorkerTag,
                     "decoder queue saturated; dropped jobs=%u queued=%u/%u "
                     "decoded=%u",
                     unsigned(dropped), unsigned(uxQueueMessagesWaiting(queue)),
                     unsigned(kAudioJobQueueDepth),
                     unsigned(decodedJobs.load()));
        return false;
    }

    void Flush()
    {
        if (queue == nullptr)
            return;
        /* No downstream ProcessDataInternal() call follows the terminal
         * flush. Let the worker distinguish an intentionally undrained tail
         * from a result-queue overflow during live reception. */
        finishing.store(true, std::memory_order_release);
        while (pending.load() != 0)
            vTaskDelay(1);
    }

    int Drain(CVectorEx<_SAMPLE>* output)
    {
        if (results == nullptr)
            return 0;
        const size_t target = size_t(output->Size());
        /* The downstream Dream sound module consumes exact 400 ms blocks.
         * FDK USAC commonly produces three 4096-sample/32-kHz AUs per job,
         * which becomes only 36,864 stereo samples at 48 kHz. Returning that
         * partial block lets the cyclic transfer buffer wrap before it ever
         * reaches the 38,400-sample writer threshold. Leave complete results
         * queued until their aggregate can fill one exact playback block. */
        if (target == 0 ||
            readySamples.load(std::memory_order_acquire) < target)
            return 0;
        int count = 0;
        while (size_t(count) < target) {
            AsyncAudioResult* result = deferredResult;
            deferredResult = nullptr;
            if (result == nullptr &&
                xQueueReceive(results, &result, pdMS_TO_TICKS(1)) != pdTRUE) {
                ESP_LOGE(kAudioWorkerTag,
                         "PCM ready-count invariant failed: ready=%u need=%u",
                         unsigned(readySamples.load()), unsigned(target));
                break;
            }

            const size_t remaining = result->pcm.size() - result->offset;
            const size_t capacity = target - size_t(count);
            const size_t copied = std::min(remaining, capacity);
            for (size_t i = 0; i < copied; ++i)
                (*output)[count + int(i)] = result->pcm[result->offset + i];
            result->offset += copied;
            count += int(copied);
            if (result->offset != result->pcm.size()) {
                /* Never put a partially consumed result back into the queue.
                 * The worker can fill the slot freed by xQueueReceive() before
                 * xQueueSendToFront() runs, making the receiver and worker
                 * block forever on full queues.  Keep the tail consumer-local
                 * and finish it on the next DRM output buffer instead. */
                deferredResult = result;
                break;
            }
            delete result;
        }
        readySamples.fetch_sub(size_t(count), std::memory_order_release);
        drainedSamples.fetch_add(uint32_t(count));
        return count;
    }

    void Stop()
    {
        if (queue == nullptr)
            return;
        Flush();
        ESP_LOGI(kAudioWorkerTag,
                 "generation jobs=%u decoded=%u good=%u aus=%u produced=%u "
                 "drained=%u dropped-jobs=%u dropped-results=%u "
                 "empty-results=%u discarded-tail-results=%u",
                 unsigned(submittedJobs.load()), unsigned(decodedJobs.load()),
                 unsigned(goodJobs.load()), unsigned(accessUnits.load()),
                 unsigned(producedSamples.load()), unsigned(drainedSamples.load()),
                 unsigned(droppedJobs.load()), unsigned(droppedResults.load()),
                 unsigned(emptyResults.load()),
                 unsigned(discardedTailResults.load()));
        AsyncAudioJob* stop = nullptr;
        xQueueSend(queue, &stop, portMAX_DELAY);
        while (running.load())
            vTaskDelay(1);
        if (taskUsesStaticStack)
            vTaskDelete(task);
        else
            vTaskDeleteWithCaps(task);
        /* ESP-IDF's SMP idle task performs the final deleted-task cleanup.
           Do not immediately recycle the same static TCB during rapid SDC
           mode churn; one tick also lets the Wi-Fi task leave its scheduler
           critical section before another pinned worker is created. */
        if (taskUsesStaticStack)
            vTaskDelay(1);
        task = nullptr;
        taskUsesStaticStack = false;
        AsyncAudioResult* result = nullptr;
        while (xQueueReceive(results, &result, 0) == pdTRUE)
            delete result;
        delete deferredResult;
        deferredResult = nullptr;
        vQueueDelete(queue);
        vQueueDelete(results);
        queue = nullptr;
        results = nullptr;
    }

    static void TaskEntry(void* context)
    {
        static_cast<AudioAsyncState*>(context)->Run();
    }

    void Run()
    {
        for (;;) {
            AsyncAudioJob* job = nullptr;
            if (xQueueReceive(queue, &job, portMAX_DELAY) != pdTRUE)
                continue;
            if (job == nullptr)
                break;
            const int64_t started = esp_timer_get_time();
            AsyncAudioResult* result = new AsyncAudioResult();
            const int64_t codecUs = Decode(job, result->pcm);
            const int64_t elapsed = esp_timer_get_time() - started;
            dream_esp32_profile_add(DREAM_PROFILE_AUDIO_DECODE, elapsed);
            workerElapsedUs += static_cast<uint64_t>(elapsed);
            codecElapsedUs += static_cast<uint64_t>(codecUs);
            const uint32_t completed = decodedJobs.load();
            if ((completed & 7u) == 0) {
                const uint64_t averageWorker = workerElapsedUs / completed;
                const uint64_t averageCodec = codecElapsedUs / completed;
                ESP_LOGI(kAudioWorkerTag,
                         "worker jobs=%u queued=%u/%u results=%u/%u "
                         "avg-job-us=%llu avg-codec-us=%llu "
                         "avg-post-yield-us=%llu",
                         unsigned(completed),
                         unsigned(uxQueueMessagesWaiting(queue)),
                         unsigned(kAudioJobQueueDepth),
                         unsigned(uxQueueMessagesWaiting(results)),
                         unsigned(kAudioResultQueueDepth),
                         static_cast<unsigned long long>(averageWorker),
                         static_cast<unsigned long long>(averageCodec),
                         static_cast<unsigned long long>(averageWorker -
                                                         averageCodec));
            }
            delete job;
            const size_t resultSamples = result->pcm.size();
            /* Bad superframes legitimately produce no PCM. Never enqueue an
             * empty result: readySamples cannot make Drain() consume it, so a
             * run of bad frames would otherwise fill the pointer queue with
             * objects that carry no playable data. */
            if (resultSamples == 0) {
                delete result;
                emptyResults.fetch_add(1);
            } else if (xQueueSend(results, &result, 0) != pdTRUE) {
                delete result;
                if (finishing.load(std::memory_order_acquire)) {
                    discardedTailResults.fetch_add(1);
                } else {
                    const uint32_t dropped = droppedResults.fetch_add(1) + 1;
                    if (dropped == 1 || (dropped & 31u) == 0)
                        ESP_LOGW(kAudioWorkerTag,
                                 "PCM result queue saturated; dropped results=%u",
                                 unsigned(dropped));
                }
            } else
                readySamples.fetch_add(resultSamples,
                                       std::memory_order_release);
            pending.fetch_sub(1);
        }
        ESP_LOGI(kAudioWorkerTag, "worker stack minimum-free=%u bytes",
                 unsigned(uxTaskGetStackHighWaterMark(nullptr)));
        running.store(false);
        vTaskSuspend(nullptr);
    }

    int64_t Decode(AsyncAudioJob* job, vector<int16_t>& pcm)
    {
        int64_t totalCodecUs = 0;
        decodedJobs.fetch_add(1);
        if (job->goodValues)
            goodJobs.fetch_add(1);
        accessUnits.fetch_add(uint32_t(job->accessUnits.size()));
        for (size_t j = 0; j < job->accessUnits.size(); ++j) {
            const int64_t accessUnitStarted = esp_timer_get_time();
            int64_t codecUs = 0;
            bool blockOK = false;
            bool blockFaulty = false;
            CAudioCodec::EDecError error = CAudioCodec::DECODER_ERROR_UNKNOWN;

            if (job->goodValues) {
                const AsyncAccessUnit& au = job->accessUnits[j];
                if (owner->inputSampleRate != owner->outputSampleRate) {
                    const int64_t codecStarted = esp_timer_get_time();
                    error = owner->codec->Decode(
                        au.bytes, au.crcBits, owner->vecTempResBufInLeft,
                        owner->vecTempResBufInRight);
                    codecUs = esp_timer_get_time() - codecStarted;
                    if (error == CAudioCodec::DECODER_ERROR_OK) {
                        const int outputSize = owner->outputSampleRate *
                            owner->vecTempResBufInLeft.Size() /
                            owner->inputSampleRate;
                        if (outputSize != owner->vecTempResBufOutCurLeft.Size()) {
                            owner->vecTempResBufOutCurLeft.Init(outputSize, 0.0);
                            owner->vecTempResBufOutCurRight.Init(outputSize, 0.0);
                            const _REAL ratio = _REAL(owner->outputSampleRate) /
                                                _REAL(owner->inputSampleRate);
                            owner->ResampleObjL.Init(
                                owner->vecTempResBufInLeft.Size(), ratio);
                            owner->ResampleObjR.Init(
                                owner->vecTempResBufInRight.Size(), ratio);
                        }
                        owner->ResampleObjL.Resample(
                            owner->vecTempResBufInLeft,
                            owner->vecTempResBufOutCurLeft);
                        owner->ResampleObjR.Resample(
                            owner->vecTempResBufInRight,
                            owner->vecTempResBufOutCurRight);
                    }
                } else {
                    const int64_t codecStarted = esp_timer_get_time();
                    error = owner->codec->Decode(
                        au.bytes, au.crcBits, owner->vecTempResBufOutCurLeft,
                        owner->vecTempResBufOutCurRight);
                    codecUs = esp_timer_get_time() - codecStarted;
                }
                totalCodecUs += codecUs;
                dream_esp32_profile_add(DREAM_PROFILE_XHE_CODEC, codecUs);
                blockOK = error == CAudioCodec::DECODER_ERROR_OK;

            }

#ifdef DREAM_EMBEDDED_MINIMAL
            const ETypeRxStatus status = blockOK
                ? (blockFaulty ? DATA_ERROR : RX_OK) : CRC_ERROR;
#else
            const ETypeRxStatus status = owner->reverb.apply(
                blockOK, blockFaulty, owner->vecTempResBufOutCurLeft,
                owner->vecTempResBufOutCurRight);
#endif
            if (blockOK && !blockFaulty)
                correctBlocks.fetch_add(1);

            (void)status;

            /* Match the synchronous decoder exactly: a bad superframe
               directory advances concealment state, but iResOutBlockSize is
               still zero because no access unit was attempted. */
            const int outputSize = job->goodValues
                ? owner->vecTempResBufOutCurLeft.Size() : 0;
            if (pcm.empty() && outputSize > 0) {
                /* One exact allocation replaces the old unconditional
                   38,400-sample reserve. Superframes with fewer AUs no
                   longer carry tens of kilobytes of unused PSRAM capacity. */
                pcm.reserve(job->accessUnits.size() * size_t(outputSize) * 2);
            }
            const size_t oldSize = pcm.size();
            pcm.resize(oldSize + size_t(outputSize) * 2);
            for (int i = 0; i < outputSize; ++i) {
                pcm[oldSize + size_t(i) * 2] =
                    Real2Sample(owner->vecTempResBufOutCurLeft[i]);
                pcm[oldSize + size_t(i) * 2 + 1] =
                    Real2Sample(owner->vecTempResBufOutCurRight[i]);
            }
            dream_esp32_profile_add(
                DREAM_PROFILE_AUDIO_POST,
                esp_timer_get_time() - accessUnitStarted - codecUs);
            /* A full xHE superframe can keep the second core busy for longer
               than the task-watchdog interval. Yield in bounded groups rather
               than after every AU: four decodes are still far below the
               watchdog window, while avoiding up to 15 scheduler ticks per
               DRM superframe on the S3. */
            if ((j & 3u) == 3u || j + 1 == job->accessUnits.size())
                vTaskDelay(1);
        }
        producedSamples.fetch_add(uint32_t(pcm.size()));
        return totalCodecUs;
    }

    CAudioSourceDecoder* owner;
    QueueHandle_t queue;
    QueueHandle_t results;
    TaskHandle_t task;
    bool taskUsesStaticStack;
    AsyncAudioResult* deferredResult;
    std::atomic<uint32_t> pending;
    std::atomic<int> correctBlocks;
    std::atomic<uint32_t> submittedJobs;
    std::atomic<uint32_t> decodedJobs;
    std::atomic<uint32_t> goodJobs;
    std::atomic<uint32_t> accessUnits;
    std::atomic<uint32_t> producedSamples;
    std::atomic<uint32_t> drainedSamples;
    std::atomic<size_t> readySamples;
    std::atomic<uint32_t> droppedJobs;
    std::atomic<uint32_t> droppedResults;
    std::atomic<uint32_t> emptyResults;
    std::atomic<uint32_t> discardedTailResults;
    uint64_t workerElapsedUs;
    uint64_t codecElapsedUs;
    std::atomic<bool> finishing;
    std::atomic<bool> running;
};
#endif

#if defined(DREAM_ESP32) && !defined(DREAM_ESP32_DUAL_CORE_AUDIO)
namespace {
struct SyncAudioStats {
    uint32_t jobs;
    uint32_t goodJobs;
    uint32_t accessUnits;
    uint32_t correctAccessUnits;
    uint32_t producedSamples;
    int32_t lastDecoderError;
};
SyncAudioStats syncAudioStats = {0, 0, 0, 0, 0, -1};
} // namespace

extern "C" void dream_embedded_audio_debug_snapshot(
    dream_embedded_audio_debug_stats* stats)
{
    if (stats == nullptr)
        return;
    stats->superframes = syncAudioStats.jobs;
    stats->good_superframes = syncAudioStats.goodJobs;
    stats->access_units = syncAudioStats.accessUnits;
    stats->correct_access_units = syncAudioStats.correctAccessUnits;
    stats->produced_samples = syncAudioStats.producedSamples;
    stats->last_decoder_error = syncAudioStats.lastDecoderError;
}
#elif defined(DREAM_ESP32)
extern "C" void dream_embedded_audio_debug_snapshot(
    dream_embedded_audio_debug_stats* stats)
{
    if (stats != nullptr)
        *stats = {};
}
#endif

#include <cstdlib>
#include <iostream>
/*#include <sstream>*/
#include <string>
/*#include <algorithm>*/
/*#include <cmath>*/
#ifdef DREAM_EMBEDDED_MINIMAL
#include "dream_embedded_null_stream.h"
#endif
#ifdef _WIN32
# include <direct.h>
#else
# include <sys/stat.h>
# include <sys/types.h>
#endif

#include "../MSC/aacsuperframe.h"
#include "../MSC/xheaacsuperframe.h"

/* Implementation *************************************************************/

CAudioSourceDecoder::CAudioSourceDecoder()
    :	bWriteToFile(false), TextMessage(false),
#ifndef DREAM_EMBEDDED_MINIMAL
      bUseReverbEffect(true),
#endif
      pAudioSuperFrame(nullptr), codec(nullptr)
#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
      , asyncAudio(nullptr)
#endif
{
#ifdef DREAM_CH32H417
    directPcmFilter.Reset();
    directPcmPrevious[0] = directPcmPrevious[1] = 0;
    directPcmPhase = 0;
    directPcmInputRate = 0;
    directPcmPreviousChannels = 0;
    directPcmPrimed = false;
# ifdef DREAM_XHE_CODEC_FFMPEG
    directPcmRecoveryFadeIn = false;
    directAudioUsed = false;
    directGoodValues = false;
    directInputGap = false;
    directNextFrame = directFrameCount = 0;
# endif
#endif
    /* Initialize Audio Codec List */
    CAudioCodec::InitCodecList();

    /* Needed by fdrmdialog.cpp to report missing codec */
    bCanDecodeAAC  = CAudioCodec::GetDecoder(CAudioParam::AC_AAC,  true) != nullptr;
    bCanDecodexHE_AAC = CAudioCodec::GetDecoder(CAudioParam::AC_xHE_AAC, true) != nullptr;
    bCanDecodeOPUS = CAudioCodec::GetDecoder(CAudioParam::AC_OPUS, true) != nullptr;
}

CAudioSourceDecoder::~CAudioSourceDecoder()
{
#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
    if (asyncAudio != nullptr) {
        asyncAudio->Stop();
        delete asyncAudio;
        asyncAudio = nullptr;
    }
#endif
    CloseDecoder();
    /* Unreference Audio Codec List */
    CAudioCodec::UnrefCodecList();
}



#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
void CAudioSourceDecoder::ClearDeferredInput()
{
    for (auto& frame : directDeferredInput)
        frame.Clear();
    directDeferredHead = directDeferredCount = 0;
}

bool CAudioSourceDecoder::DeferInputFrame(CSingleBuffer<_BINARY>& input)
{
    const int count = input.GetFillLevel();
    if (count == 0)
        return true;
    const bool preserve = directDeferredCount < kDeferredAudioFrames;
    if (!preserve) {
        NotifyInputOverrun();
        directDeferredHead = (directDeferredHead + 1) % kDeferredAudioFrames;
        --directDeferredCount;
    }

    /* The demux reuses its output slot for each incoming DRM frame. Queue
       complete logical frames while the audio decoder is busy or the DAC
       already holds enough decoded PCM. */
    const unsigned tail = (directDeferredHead + directDeferredCount) %
                          kDeferredAudioFrames;
    auto& frame = directDeferredInput[tail];
    frame.Init(count);
    frame.Clear();
    auto* old = input.Get(count);
    auto* saved = frame.QueryWriteBuffer();
    std::memcpy(&(*saved)[0], &(*old)[0], count * sizeof(_BINARY));
    saved->SetExData(old->GetExData());
    frame.Put(count);
    ++directDeferredCount;
    return preserve;
}

#if defined(DREAM_CH32_ASYNC_DAC_AUDIO) || defined(DREAM_CH32_ASYNC_USB_AUDIO)
extern "C" int dream_ch32_audio_init_ready(void) __attribute__((weak));
#endif
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
extern "C" int dream_ch32_dac_decode_ready(unsigned) __attribute__((weak));
#endif

bool CAudioSourceDecoder::ProcessData(CParameter& parameters,
    CBuffer<_BINARY>& input, CBuffer<_SAMPLE>& output)
{
    if (directAudioUsed)
        return false;
#if defined(DREAM_CH32_ASYNC_DAC_AUDIO) || defined(DREAM_CH32_ASYNC_USB_AUDIO)
    // The first avcodec_open2() needs nearly the full RF queue.
    if (bDoInit && dream_ch32_audio_init_ready && !dream_ch32_audio_init_ready())
        return false;
#endif
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
    if (!bDoInit && dream_ch32_dac_decode_ready) {
        // The MCU's xHE decoder produces at most 4096 mono PCM samples.
        const unsigned frames =
            eAudioCoding == CAudioParam::AC_xHE_AAC && inputSampleRate > 0 && outputSampleRate > 0
                ? (4096u * outputSampleRate + inputSampleRate - 1u) / inputSampleRate
                : 0u;
        if (!dream_ch32_dac_decode_ready(frames))
            return false;
    }
#endif
    if (dream_ch32_audio_burst_probe)
        dream_ch32_audio_burst_probe(bDoInit ? 2u : 1u);
    if (bDoInit) {
        directNextFrame = directFrameCount = 0;
        /* Codec setup can consume most of the RF queue's runway by itself.
           Leave the first AU queued until a later input-processing cycle. */
        CReceiverModul<_BINARY, _SAMPLE>::Init(parameters, output);
        bDoInit = false;
        directAudioUsed = true;
        if (dream_ch32_audio_burst_probe) dream_ch32_audio_burst_probe(0);
        return false;
    }
    if (directNextFrame < directFrameCount) {
        pvecOutputData = output.QueryWriteBuffer();
        ProcessDataThreadSave(parameters);
        if (bResetBuf) {
            bResetBuf = false;
            output.Clear();
        } else {
            output.Put(iOutputBlockSize);
        }
        directAudioUsed = true;
        if (dream_ch32_audio_burst_probe) dream_ch32_audio_burst_probe(0);
        return true;
    }
    while (directDeferredCount != 0 &&
           directDeferredInput[directDeferredHead].GetFillLevel() != iInputBlockSize) {
        directDeferredInput[directDeferredHead].Clear();
        directDeferredHead = (directDeferredHead + 1) % kDeferredAudioFrames;
        --directDeferredCount;
    }
    const bool deferred = directDeferredCount != 0;
    CBuffer<_BINARY>& next = deferred
        ? static_cast<CBuffer<_BINARY>&>(directDeferredInput[directDeferredHead])
        : input;
    const bool processed = CReceiverModul<_BINARY, _SAMPLE>::ProcessData(
        parameters, next, output);
    if (deferred && next.GetFillLevel() == 0) {
        directDeferredHead = (directDeferredHead + 1) % kDeferredAudioFrames;
        --directDeferredCount;
    }
    directAudioUsed = processed;
    if (dream_ch32_audio_burst_probe) dream_ch32_audio_burst_probe(0);
    return processed;
}
#endif

void
CAudioSourceDecoder::ProcessDataInternal(CParameter & Parameters)
{
    bool bCurBlockOK;
    bool bGoodValues = false;
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    const bool resuming = directNextFrame < directFrameCount;
    if (resuming) {
        bGoodValues = directGoodValues;
    } else {
#endif

    Parameters.Lock();
    Parameters.vecbiAudioFrameStatus.Init(0);
    Parameters.vecbiAudioFrameStatus.ResetBitAccess();
    Parameters.Unlock();

    /* Check if something went wrong in the initialization routine */
    if (DoNotProcessData)
    {
        return;
    }

    //cerr << "got one logical frame of length " << pvecInputData->Size() << " bits" << endl;

    /* Text Message ********************************************************** */
    if (bTextMessageUsed)
    {
        /* Decode last four bytes of input block for text message */
        for (int i = 0; i < SIZEOF__BYTE * NUM_BYTES_TEXT_MESS_IN_AUD_STR; i++)
            vecbiTextMessBuf[i] = (*pvecInputData)[iInputBlockSize - SIZEOF__BYTE * NUM_BYTES_TEXT_MESS_IN_AUD_STR + i];

        TextMessage.Decode(vecbiTextMessBuf);
    }

    /* Audio data header parsing ********************************************* */
    /* Check if audio shall not be decoded */
    if (DoNotProcessAudDecoder)
    {
        return;
    }

    /* Reset bit extraction access */
    (*pvecInputData).ResetBitAccess();

#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    if (directInputGap) {
        if (eAudioCoding == CAudioParam::AC_xHE_AAC)
            static_cast<XHEAACSuperFrame*>(pAudioSuperFrame)->reset();
        codec->DecNotifyDiscontinuity();
        directInputGap = false;
    }
#endif
    bGoodValues = pAudioSuperFrame->parse(*pvecInputData);
    if (!bGoodValues)
        codec->DecNotifyDiscontinuity();
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
        directGoodValues = bGoodValues;
        directNextFrame = 0;
        directFrameCount = pAudioSuperFrame->getNumFrames();
    }
#endif

    /* Audio decoding ******************************************************** */
    /* Init output block size to zero, this variable is also used for
       determining the position for writing the output vector */
    iOutputBlockSize = 0;
#if defined(DREAM_STM32H743) || defined(DREAM_CH32H417)
    uint32_t directlyPublishedSamples = 0;
#endif
#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
    if (asyncAudio != nullptr && asyncAudio->queue == nullptr &&
        !asyncAudio->Start()) {
        ESP_LOGW(kAudioWorkerTag,
                 "could not start audio worker; using synchronous decode");
        delete asyncAudio;
        asyncAudio = nullptr;
    }
    if (asyncAudio != nullptr) {
        iOutputBlockSize = asyncAudio->Drain(pvecOutputData);
        AsyncAudioJob* job = new AsyncAudioJob();
        job->goodValues = bGoodValues;
        const unsigned frameCount = pAudioSuperFrame->getNumFrames();
        job->accessUnits.resize(frameCount);
        if (bGoodValues) {
            for (unsigned j = 0; j < frameCount; ++j) {
                pAudioSuperFrame->getFrame(job->accessUnits[j].bytes,
                                           job->accessUnits[j].crcBits, j);
            }
        }
        if (!asyncAudio->Submit(job))
            delete job;
        return;
    }
#endif
    int iResOutBlockSize = 0;
    const unsigned numAudioFrames = pAudioSuperFrame->getNumFrames();
    //cerr << "audio superframe with " << numAudioFrames << " frames" << endl;
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    const unsigned firstFrame = directNextFrame;
    const unsigned endFrame = std::min(numAudioFrames, firstFrame + 1u);
#else
    const unsigned firstFrame = 0;
    const unsigned endFrame = numAudioFrames;
#endif
    for (unsigned j = firstFrame; j < endFrame; j++)
    {
        bool bCurBlockFaulty = false; // just for Opus or any other codec with FEC
#ifdef DREAM_CH32H417
        const int16_t* directPcm = nullptr;
        int directChannels = 0;
        int directInputFrames = 0;
        int directOutputFrames = 0;
        bool directPcmUsable = false;
# ifdef DREAM_XHE_CODEC_FFMPEG
        bool concealDirectPcm = false;
# endif
#endif

        if (bGoodValues)
        {
            CAudioCodec::EDecError eDecError;
            /* Retain the encoded-AU capacity across calls.  A loop-local
               vector allocated and freed up to four times per DRM frame,
               creating permanent hot-path heap traffic on MCU targets. */
#ifdef DREAM_CH32H417
            vector<uint8_t>& audio_frame = directEncodedFrame;
#else
            vector<uint8_t> audio_frame;
#endif
            uint8_t aac_crc_bits;
            pAudioSuperFrame->getFrame(audio_frame, aac_crc_bits, j);
#ifdef DREAM_CH32H417
            const dream_profile_sample codecStarted = dream_profile_now();
            eDecError = codec->DecodeInterleavedS16(
                audio_frame, aac_crc_bits, directPcm,
                directInputFrames, directChannels);
            dream_profile_commit(DREAM_PROFILE_XHE_CODEC, codecStarted);
            directPcmUsable =
                (eDecError == CAudioCodec::DECODER_ERROR_OK
# ifdef DREAM_XHE_CODEC_FFMPEG
                 || eDecError == CAudioCodec::DECODER_ERROR_CORRUPTED
# endif
                ) &&
                directPcm != nullptr && directInputFrames > 0 &&
                (directChannels == 1 || directChannels == 2) &&
                inputSampleRate > 0 &&
                (outputSampleRate >= inputSampleRate ||
                 (directChannels == 1 && outputSampleRate == 32000 &&
                  (inputSampleRate == 38400 || inputSampleRate == 48000))) &&
                outputSampleRate <= inputSampleRate * 8 &&
                outputSampleRate <= 65535 &&
                uint32_t(directInputFrames) <=
                    UINT32_MAX / uint32_t(outputSampleRate);
            if (directPcmUsable) {
                bCurBlockFaulty =
                    eDecError != CAudioCodec::DECODER_ERROR_OK;
                if (directPcmInputRate != inputSampleRate) {
                    directPcmFilter.Reset();
                    directPcmPrimed = false;
                    directPcmPhase = uint32_t(inputSampleRate);
                    directPcmInputRate = inputSampleRate;
                }

                /* Count the exact number of samples that the streaming
                   rational interpolator below will emit.  phase denotes the
                   next output point within an input interval in units of the
                   output rate.  This supports rates such as 32 -> 48 kHz
                   without a float buffer or any heap allocation. */
                const uint32_t span = uint32_t(directInputFrames) *
                    uint32_t(outputSampleRate);
                if (directPcmPhase <= span) {
                    directOutputFrames = int(
                        (span - directPcmPhase) /
                        uint32_t(inputSampleRate) + 1u);
                }
                iResOutBlockSize = directOutputFrames;
            } else if (eDecError == CAudioCodec::DECODER_ERROR_OK) {
                /* The MCU profile deliberately has no allocation-heavy float
                   fallback. Reject unsupported rate conversions safely. */
                eDecError = CAudioCodec::DECODER_ERROR_UNKNOWN;
            }
            if (eDecError != CAudioCodec::DECODER_ERROR_OK &&
                !directPcmUsable) {
                directPcm = nullptr;
#ifdef DREAM_XHE_CODEC_FFMPEG
                /* This constrained FFmpeg profile always emits one 4096-frame
                   4:1 eSBR AU. Preserve that AU's wall-clock duration while
                   the decoder rejects damaged input; omitting it would splice
                   the surrounding programme together. */
                if (inputSampleRate > 0 && outputSampleRate > 0) {
                    directOutputFrames = int(
                        (uint64_t(4096) * uint32_t(outputSampleRate) +
                         uint32_t(inputSampleRate) - 1u) /
                        uint32_t(inputSampleRate));
                    iResOutBlockSize = directOutputFrames;
                    concealDirectPcm = directOutputFrames > 0;
                } else
#endif
                iResOutBlockSize = 0;
            }
#else
            if(inputSampleRate != outputSampleRate) {
                eDecError = codec->Decode(audio_frame, aac_crc_bits, vecTempResBufInLeft, vecTempResBufInRight);
                if(eDecError==CAudioCodec::DECODER_ERROR_OK) {
                    /* Resample data */
                    iResOutBlockSize = outputSampleRate * vecTempResBufInLeft.Size() / inputSampleRate;
                    if(iResOutBlockSize != vecTempResBufOutCurLeft.Size()) { // NOOP for AAC, needed for xHE-AAC
                        vecTempResBufOutCurLeft.Init(iResOutBlockSize, 0.0);
                        vecTempResBufOutCurRight.Init(iResOutBlockSize, 0.0);
                        _REAL rRatio = _REAL(outputSampleRate) / _REAL(inputSampleRate);
                        ResampleObjL.Init(vecTempResBufInLeft.Size(), rRatio);
                        ResampleObjR.Init(vecTempResBufInLeft.Size(), rRatio);
                    }

                    ResampleObjL.Resample(vecTempResBufInLeft, vecTempResBufOutCurLeft);
                    ResampleObjR.Resample(vecTempResBufInRight, vecTempResBufOutCurRight);
                }
            }
            else {
                eDecError = codec->Decode(audio_frame, aac_crc_bits, vecTempResBufOutCurLeft, vecTempResBufOutCurRight);
            }
            iResOutBlockSize = vecTempResBufOutCurLeft.Size();
#endif

#ifdef DREAM_CH32H417
            bCurBlockOK = directPcmUsable;
#else
            bCurBlockOK = (eDecError == CAudioCodec::DECODER_ERROR_OK);
#endif
#if defined(DREAM_ESP32) && !defined(DREAM_ESP32_DUAL_CORE_AUDIO)
            syncAudioStats.lastDecoderError = static_cast<int32_t>(eDecError);
#endif

            /* The former loop-local guard was always false on entry, so make
               the actual once-per-frame behavior explicit. */
            Parameters.Lock();
            int iCurSelAudioServ = Parameters.GetCurSelAudioService();
            codec->DecUpdate(Parameters.Service[unsigned(iCurSelAudioServ)].AudioParam);
            Parameters.Unlock();
            /* OPH: add frame status to vector for RSCI */
            Parameters.Lock();
            Parameters.vecbiAudioFrameStatus.Add(eDecError == CAudioCodec::DECODER_ERROR_OK ? 0 : 1);
            Parameters.Unlock();
        }
        else
        {
            /* DRM super-frame header was wrong, set flag to "bad block" */
            bCurBlockOK = false;
            /* OPH: update audio status vector for RSCI */
            Parameters.Lock();
            Parameters.vecbiAudioFrameStatus.Add(1);
            Parameters.Unlock();
#if defined(DREAM_ESP32) && !defined(DREAM_ESP32_DUAL_CORE_AUDIO)
            syncAudioStats.lastDecoderError = -2;
#endif
        }

        // This code is independent of particular audio source type and should work with all codecs

        /* Postprocessing of audio blocks, status informations -------------- */
#ifdef DREAM_EMBEDDED_MINIMAL
        const ETypeRxStatus status = bCurBlockOK
            ? (bCurBlockFaulty ? DATA_ERROR : RX_OK) : CRC_ERROR;
#else
        const ETypeRxStatus status = reverb.apply(
            bCurBlockOK, bCurBlockFaulty,
            vecTempResBufOutCurLeft, vecTempResBufOutCurRight);
#endif

        if (bCurBlockOK && !bCurBlockFaulty)
        {
            /* Increment correctly decoded audio blocks counter */
            iNumCorDecAudio++;
#if defined(DREAM_ESP32) && !defined(DREAM_ESP32_DUAL_CORE_AUDIO)
            ++syncAudioStats.correctAccessUnits;
#endif
        }

        //{
            //double l = 0.0, r = 0.0;
            //for(int i=0; i<vecTempResBufOutCurLeft.Size(); i++) {
            //    l += vecTempResBufOutCurLeft[i];
            //    r += vecTempResBufOutCurRight[i];
            //}
            //cerr << "energy after resampling and reverb left " << (l/vecTempResBufOutCurLeft.Size()) << " right " << (l/vecTempResBufOutCurRight.Size()) << endl;
        //}

        Parameters.Lock();
        Parameters.ReceiveStatus.SLAudio.SetStatus(status);
        Parameters.ReceiveStatus.LLAudio.SetStatus(status);
        Parameters.AudioComponentStatus[unsigned(Parameters.GetCurSelAudioService())].SetStatus(status);
        Parameters.Unlock();

        const int decodedSamples = iResOutBlockSize * 2;
#if defined(DREAM_STM32H743) || defined(DREAM_CH32H417)
        /* xHE access units form a continuous stream and are not aligned to
           DRM's 400 ms logical frames.  A periodic fourth 4096-sample AU does
           not fit behind the usual three in the compact MCU workspace. Flush
           the completed prefix before writing that AU instead of dropping it
           or increasing SRAM.  Normal three-AU frames retain one batched sink
           call, which is important for single-threaded receiver scheduling. */
        if (iOutputBlockSize > 0 &&
            iOutputBlockSize + decodedSamples > pvecOutputData->Size()) {
            (void)dream_esp32_consume_pcm(
                reinterpret_cast<const int16_t*>(&(*pvecOutputData)[0]),
                size_t(iOutputBlockSize), uint32_t(outputSampleRate), 2u);
            directlyPublishedSamples += uint32_t(iOutputBlockSize);
            iOutputBlockSize = 0;
        }
#endif
        /* A damaged xHE directory must never turn into a transfer-buffer
         * overwrite.  The normal maximum is sized in InitInternal below. */
        if (iOutputBlockSize + decodedSamples > pvecOutputData->Size())
        {
            cerr << "audio source: decoded PCM burst exceeds transfer buffer ("
                 << iOutputBlockSize + decodedSamples << " > "
                 << pvecOutputData->Size() << " samples); dropping access unit"
                 << endl;
            continue;
        }

#ifdef DREAM_CH32H417
# ifdef DREAM_XHE_CODEC_FFMPEG
        if (concealDirectPcm) {
            /* Ramp the last valid sample down before the silent replacement
               AU. Keep a pending fade-in so recovery cannot introduce a
               second full-scale edge at the next valid frame. */
            const int fadeFrames = std::min(iResOutBlockSize, 32);
            for (int i = 0; i < fadeFrames; ++i) {
                const int gain = fadeFrames - i - 1;
                for (int channel = 0; channel < 2; ++channel) {
                    (*pvecOutputData)[iOutputBlockSize + i * 2 + channel] =
                        int16_t(int32_t(directPcmPrevious[channel]) * gain /
                                fadeFrames);
                }
            }
            for (int i = fadeFrames; i < iResOutBlockSize; ++i) {
                (*pvecOutputData)[iOutputBlockSize + i * 2] = 0;
                (*pvecOutputData)[iOutputBlockSize + i * 2 + 1] = 0;
            }
            directPcmFilter.Reset();
        directPcmPrevious[0] = directPcmPrevious[1] = 0;
            directPcmPhase = uint32_t(inputSampleRate);
            directPcmInputRate = inputSampleRate;
            directPcmPreviousChannels = 1;
            directPcmPrimed = true;
            directPcmRecoveryFadeIn = true;
        } else
# endif
        if (directPcm != nullptr && inputSampleRate == outputSampleRate &&
            directChannels == 2) {
            std::memcpy(&(*pvecOutputData)[iOutputBlockSize], directPcm,
                        size_t(directInputFrames) * 2 * sizeof(int16_t));
            directPcmPrevious[0] = directPcm[2 * directInputFrames - 2];
            directPcmPrevious[1] = directPcm[2 * directInputFrames - 1];
            directPcmPhase = uint32_t(inputSampleRate);
            directPcmInputRate = inputSampleRate;
            directPcmPreviousChannels = 2;
            directPcmPrimed = true;
        } else if (directPcm != nullptr &&
                   inputSampleRate == outputSampleRate &&
                   directChannels == 1) {
            /* Native-rate mono needs channel duplication, not resampling.
               Preserve the established -6 dB mono gain while avoiding the
               phase loop and per-sample interpolation division entirely. */
            for (int i = 0; i < directInputFrames; ++i) {
                const int16_t sample = int16_t(directPcm[i] / 2);
                (*pvecOutputData)[iOutputBlockSize + i * 2] = sample;
                (*pvecOutputData)[iOutputBlockSize + i * 2 + 1] = sample;
            }
            directPcmPrevious[0] = directPcmPrevious[1] =
                int16_t(directPcm[directInputFrames - 1] / 2);
            directPcmPhase = uint32_t(inputSampleRate);
            directPcmInputRate = inputSampleRate;
            directPcmPreviousChannels = 1;
            directPcmPrimed = true;
        } else if (directPcm != nullptr) {
            if (directChannels != directPcmPreviousChannels) {
                directPcmPrimed = false;
                directPcmPhase = uint32_t(inputSampleRate);
            }
            const bool input48k = inputSampleRate == 48000;
            const bool filterMono = outputSampleRate == 32000 &&
                (inputSampleRate == 38400 || input48k);
            int outputFrame = 0;
            for (int i = 0; i < directInputFrames; ++i) {
                int32_t current[2];
                if (directChannels == 1) {
                    const int16_t mono = int16_t(directPcm[i] / 2);
                    current[0] = current[1] =
                        filterMono ? directPcmFilter.Push(mono, input48k) : mono;
                } else {
                    current[0] = directPcm[2 * i];
                    current[1] = directPcm[2 * i + 1];
                }
                if (!directPcmPrimed) {
                    directPcmPrevious[0] = current[0];
                    directPcmPrevious[1] = current[1];
                    directPcmPrimed = true;
                }
                while (directPcmPhase <= uint32_t(outputSampleRate)) {
                    for (int channel = 0; channel < 2; ++channel) {
                        const int32_t delta =
                            current[channel] - directPcmPrevious[channel];
                        /* |delta| <= 65535, phase <= outputSampleRate <=
                           48000 in the MCU audio path.  The unsigned product
                           fits 32 bits and preserves truncation toward zero
                           without software 64-bit division per PCM sample. */
                        const uint32_t magnitude = uint32_t(
                            delta < 0 ? -delta : delta);
                        const uint32_t scaled =
                            magnitude * directPcmPhase /
                            uint32_t(outputSampleRate);
                        (*pvecOutputData)[iOutputBlockSize +
                            outputFrame * 2 + channel] = int16_t(
                                directPcmPrevious[channel] +
                                (delta < 0 ? -int32_t(scaled) :
                                             int32_t(scaled)));
                    }
                    ++outputFrame;
                    directPcmPhase += uint32_t(inputSampleRate);
                }
                directPcmPhase -= uint32_t(outputSampleRate);
                directPcmPrevious[0] = current[0];
                directPcmPrevious[1] = current[1];
            }
            /* The count and renderer must remain identical: disagreement is
               a memory-safety bug, not an audio-quality issue. */
            if (outputFrame != directOutputFrames)
                iResOutBlockSize = outputFrame;
            directPcmPreviousChannels = directChannels;
        } else
#endif
        /* Conversion from _REAL to _SAMPLE with special function */
        for (int i = 0; i < iResOutBlockSize; i++)
        {
            (*pvecOutputData)[iOutputBlockSize + i * 2] = Real2Sample(vecTempResBufOutCurLeft[i]);	/* Left channel */
            (*pvecOutputData)[iOutputBlockSize + i * 2 + 1] = Real2Sample(vecTempResBufOutCurRight[i]);	/* Right channel */
        }

#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
        if (!concealDirectPcm && directPcmRecoveryFadeIn &&
            iResOutBlockSize > 0) {
            const int fadeFrames = std::min(iResOutBlockSize, 32);
            for (int i = 0; i < fadeFrames; ++i) {
                const int gain = i + 1;
                (*pvecOutputData)[iOutputBlockSize + i * 2] = int16_t(
                    int32_t((*pvecOutputData)[iOutputBlockSize + i * 2]) *
                    gain / fadeFrames);
                (*pvecOutputData)[iOutputBlockSize + i * 2 + 1] = int16_t(
                    int32_t((*pvecOutputData)[iOutputBlockSize + i * 2 + 1]) *
                    gain / fadeFrames);
            }
            directPcmRecoveryFadeIn = false;
        }
#endif

        /* Add new block to output block size ("* 2" for stereo output block) */
        iOutputBlockSize += decodedSamples;

        //if(iOutputBlockSize==0) {
            //cerr << "iOutputBlockSize is zero" << endl;
        //}
        //else {
            //double d=0.0;
            //for (int i = 0; i < iOutputBlockSize; i++)
            //{
            //    double n = (*pvecOutputData)[i];
            //    d += n*n;
            //}
            //cerr << "energy after converting " << iOutputBlockSize << " samples back to int " << sqrt(d/iOutputBlockSize) << endl;
        //}

    }

#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    directNextFrame = endFrame;
#endif

#if (defined(DREAM_STM32H743) || defined(DREAM_CH32H417)) && defined(DREAM_XHE_CODEC_FFMPEG)
    if (!bGoodValues && outputSampleRate > 0 &&
        pvecOutputData->Size() >= 2) {
        /* A corrupt xHE directory has no trustworthy AU count: invalidate()
           intentionally returns an empty list.  It still represents one
           complete 400 ms DRM logical frame.  Publishing no PCM here drains
           the reservoir and turns isolated RF errors into a long DMA
           underrun/rebuffer cycle.  Supply the missing clock time explicitly,
           in chunks that fit the compact transfer vector.  This is the same
           framework responsibility documented by FDK when no decoder output
           is valid; fade the last sample out and the next valid block in as
           the full Dream reverb path does. */
        size_t framesLeft = size_t(outputSampleRate) * 2u / 5u;
        const size_t capacityFrames = size_t(pvecOutputData->Size()) / 2u;
        bool firstChunk = true;
        while (framesLeft != 0) {
            const size_t frames = std::min(framesLeft, capacityFrames);
            std::memset(&(*pvecOutputData)[0], 0,
                        frames * 2u * sizeof((*pvecOutputData)[0]));
            if (firstChunk) {
                const size_t fadeFrames = std::min<size_t>(frames, 32u);
                for (size_t i = 0; i < fadeFrames; ++i) {
                    const int32_t gain = int32_t(fadeFrames - i - 1u);
                    for (size_t channel = 0; channel < 2u; ++channel) {
                        (*pvecOutputData)[int(2u * i + channel)] = int16_t(
                            int32_t(directPcmPrevious[channel]) * gain /
                            int32_t(fadeFrames));
                    }
                }
                firstChunk = false;
            }
            const size_t samples = frames * 2u;
            (void)dream_esp32_consume_pcm(
                reinterpret_cast<const int16_t*>(&(*pvecOutputData)[0]),
                samples, uint32_t(outputSampleRate), 2u);
            directlyPublishedSamples += uint32_t(samples);
            framesLeft -= frames;
        }
        directPcmFilter.Reset();
        directPcmPrevious[0] = directPcmPrevious[1] = 0;
        directPcmPhase = uint32_t(inputSampleRate);
        directPcmInputRate = inputSampleRate;
        directPcmPreviousChannels = 1;
        directPcmPrimed = true;
        directPcmRecoveryFadeIn = true;
    }
#endif

#ifdef DREAM_CH32H417
    static const bool audioTiming = false;
#else
    static const bool audioTiming =
        std::getenv("DREAM_AUDIO_TIMING") != nullptr;
#endif
    if (audioTiming)
        cerr << "audio source: aus=" << numAudioFrames
             << " output=" << iOutputBlockSize / 2 << " frames"
             << " capacity=" << pvecOutputData->Size() / 2 << " frames"
             << endl;
#if defined(DREAM_ESP32) && !defined(DREAM_ESP32_DUAL_CORE_AUDIO)
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    if (!resuming) {
#endif
    ++syncAudioStats.jobs;
    if (bGoodValues)
        ++syncAudioStats.goodJobs;
    syncAudioStats.accessUnits += numAudioFrames;
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    }
#endif
    uint32_t producedSamples = uint32_t(iOutputBlockSize);
#if defined(DREAM_STM32H743) || defined(DREAM_CH32H417)
    producedSamples += directlyPublishedSamples;
#endif
    syncAudioStats.producedSamples += producedSamples;
#endif
#if defined(DREAM_STM32H743) || defined(DREAM_CH32H417)
    /* Conventional paths that did not publish inside the AU loop still
       bypass CWriteData's second 400 ms accumulation buffer here. */
    if (iOutputBlockSize > 0) {
        (void)dream_esp32_consume_pcm(
            reinterpret_cast<const int16_t*>(&(*pvecOutputData)[0]),
            size_t(iOutputBlockSize), uint32_t(outputSampleRate), 2u);
        iOutputBlockSize = 0;
    }
#endif
}

void
CAudioSourceDecoder::InitInternal(CParameter & Parameters)
{
    /* Close previous decoder instance if any */
    CloseDecoder();

    /* Init error flags and output block size parameter. The output block
       size is set in the processing routine. We must set it here in case
       of an error in the initialization, this part in the processing
       routine is not being called */
    DoNotProcessAudDecoder = false;
    DoNotProcessData = false;
    iOutputBlockSize = 0;

    /* Set audiodecoder to empty string - means "unknown" and "can't decode" to GUI */
    audiodecoder = "";

#ifndef DREAM_NO_EXCEPTIONS
    try
    {
#endif
        Parameters.Lock();

        /* Init counter for correctly decoded audio blocks */
        iNumCorDecAudio = 0;

        /* Init "audio was ok" flag */
#ifndef DREAM_EMBEDDED_MINIMAL
        bAudioWasOK = true;
#endif

         /* Get number of total input bits for this module */
         iInputBlockSize = Parameters.iNumAudioDecoderBits;

        /* Get current selected audio service */
        CService& service = Parameters.Service[unsigned(Parameters.GetCurSelAudioService())];

        /* Get current audio coding */
        eAudioCoding = service.AudioParam.eAudioCoding;

        /* The requirement for this module is that the stream is used and the service is an audio service. Check it here */
        if ((service.eAudDataFlag != CService::SF_AUDIO) || (service.AudioParam.iStreamID == STREAM_ID_NOT_USED))
        {
#ifdef DREAM_NO_EXCEPTIONS
            Parameters.Unlock();
            DoNotProcessData = true;
            return;
#else
            throw CInitErr(ET_ALL);
#endif
        }

        /* Current audio stream ID */
        unsigned curAudioStreamID =  unsigned(service.AudioParam.iStreamID);

        int iTotalFrameSize = Parameters.Stream[curAudioStreamID].iLenPartA+Parameters.Stream[curAudioStreamID].iLenPartB;

        /* Init text message application ------------------------------------ */
        if (service.AudioParam.bTextflag)
        {
            bTextMessageUsed = true;

            /* Get a pointer to the string */
            TextMessage.Init(&service.AudioParam.strTextMessage);

            /* Init vector for text message bytes */
            vecbiTextMessBuf.Init(SIZEOF__BYTE * NUM_BYTES_TEXT_MESS_IN_AUD_STR);

            iTotalFrameSize -= NUM_BYTES_TEXT_MESS_IN_AUD_STR;
        }
        else {
            bTextMessageUsed = false;
        }
        if(eAudioCoding==CAudioParam::AC_xHE_AAC) {
            XHEAACSuperFrame* p = new XHEAACSuperFrame();
            // part B should be enough as xHE-AAC MUST be EEP but its easier to just add them
            p->init(service.AudioParam, unsigned(iTotalFrameSize));
            pAudioSuperFrame = p;
        }
        else {
            AACSuperFrame *p = new AACSuperFrame();
            p->init(service.AudioParam,  Parameters.GetWaveMode(), unsigned(Parameters.Stream[curAudioStreamID].iLenPartA), unsigned(Parameters.Stream[curAudioStreamID].iLenPartB));
            pAudioSuperFrame = p;
        }
        /* Get decoder instance */
        codec = CAudioCodec::GetDecoder(eAudioCoding);

        if (codec->CanDecode(eAudioCoding))
            audiodecoder = codec->DecGetVersion();

        if(bWriteToFile)
        {
            codec->openFile(Parameters);
        }
        else {
            codec->closeFile();
        }

        codec->Init(service.AudioParam, iInputBlockSize);

        /* Init decoder */
        codec->DecOpen(service.AudioParam, inputSampleRate);
        if (inputSampleRate == 0) {
            cerr << "DecOpen sample rate was zero - this should not happen" << endl;
#ifdef DREAM_NO_EXCEPTIONS
            Parameters.Unlock();
            DoNotProcessAudDecoder = true;
            return;
#else
            throw CInitErr(ET_AUDDECODER);
#endif
            //inputSampleRate = 12000; //mjf - 05May19 - stops this from dying in Mode C TODO
        }

#ifndef DREAM_CH32H417
        int iLenDecOutPerChan = 0; // no need to use the one from the codec
        unsigned numFrames = unsigned(pAudioSuperFrame->getNumFrames());
        if(numFrames==0) {
            // xHE-AAC - can't tell yet!
        }
        else {
            int samplesPerChannelPerSuperFrame = int(pAudioSuperFrame->getSuperFrameDurationMilliseconds()) * inputSampleRate / 1000;
            iLenDecOutPerChan = samplesPerChannelPerSuperFrame / int(numFrames);
        }
#endif

        /* set string for GUI */
        Parameters.audiodecoder = audiodecoder;

        /* Set number of Audio frames for log file */
        // TODO Parameters.iNumAudioFrames = iNumAudioFrames;

        outputSampleRate = Parameters.GetAudSampleRate();
        Parameters.Unlock();

        /* The xHE directory has a 4-bit frame-border count, so a logical DRM
         * frame can complete as many as 15 access units at once. libxaac can
         * return up to 4096 samples per channel for each one. Size both the
         * processing scratch and cyclic transfer buffer for that worst-case
         * burst plus the sub-400-ms remainder already waiting for playback. */
        int iMaxLenResamplerOutput;
        if (eAudioCoding == CAudioParam::AC_xHE_AAC)
        {
#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
            /* AsyncAudioResult owns the complete access-unit burst. Drain()
             * copies at most one normal 400 ms playback block and retains a
             * cursor into the result for the next call. Therefore the Dream
             * transfer ring does not also need to duplicate the theoretical
             * 15-AU burst. This removes two 445,440-byte buffers at 48 kHz. */
            iMaxLenResamplerOutput = int(
                _REAL(outputSampleRate) * 0.4f * 2); /* stereo */
#else
# ifdef DREAM_CH32H417
            /* All access units in one DRM logical frame jointly represent
             * 400 ms, not 15 independent 4096-sample frames.  The old
             * defensive product reserved 445 Ki samples at startup.  Keep
             * one physically possible frame; the per-AU bound below still
             * rejects a damaged directory before it can overwrite the ring. */
            iMaxLenResamplerOutput = DREAM_EMBEDDED_AUDIO_TRANSFER_SAMPLES;
# else
            const int maxAccessUnits = 15;
            const int maxDecodedSamplesPerAccessUnit = 4096;
            const int maxResampledSamplesPerAccessUnit =
                (outputSampleRate * maxDecodedSamplesPerAccessUnit +
                 inputSampleRate - 1) / inputSampleRate;
            const int maxBurstSamples = maxAccessUnits *
                maxResampledSamplesPerAccessUnit * 2; /* stereo */
            const int playbackRemainderSamples = int(
                _REAL(outputSampleRate) * 0.4f * 2); /* stereo */
            iMaxLenResamplerOutput =
                maxBurstSamples + playbackRemainderSamples;
# endif
#endif
        }
        else
        {
            /* Conventional AAC logical frames correspond to 400 ms. Keep a
             * second frame of headroom, matching the historical behaviour. */
            iMaxLenResamplerOutput = int(
                _REAL(outputSampleRate) * 0.4f * 2 /* stereo */) * 2;
        }

#ifndef DREAM_CH32H417
        if(inputSampleRate != outputSampleRate) {
            _REAL rRatio = _REAL(outputSampleRate) / _REAL(inputSampleRate);
            /* Init resample objects */
            ResampleObjL.Init(iLenDecOutPerChan, rRatio);
            ResampleObjR.Init(iLenDecOutPerChan, rRatio);
        }
#endif

#ifndef DREAM_CH32H417
        int iResOutBlockSize;
        if (inputSampleRate == 0)
            iResOutBlockSize = iLenDecOutPerChan;
        else
            iResOutBlockSize = outputSampleRate * iLenDecOutPerChan / inputSampleRate;
#endif

        //cerr << "output block size per channel " << iResOutBlockSize << " = samples " << iLenDecOutPerChan << " * " << Parameters.GetAudSampleRate() << " / " << iAudioSampleRate << endl;

        /* Additional buffers needed for resampling since we need conversation
           between _REAL and _SAMPLE. We have to init the buffers with
           zeros since it can happen, that we have bad CRC right at the
           start of audio blocks */
#ifndef DREAM_CH32H417
        {
            vecTempResBufInLeft.Init(iLenDecOutPerChan, 0.0);
            vecTempResBufInRight.Init(iLenDecOutPerChan, 0.0);
            vecTempResBufOutCurLeft.Init(iResOutBlockSize, 0.0);
            vecTempResBufOutCurRight.Init(iResOutBlockSize, 0.0);
        }
#else
        directPcmFilter.Reset();
        directPcmPrimed = false;
        directPcmPhase = 0;
        directPcmInputRate = 0;
        directPcmPreviousChannels = 0;
# ifdef DREAM_XHE_CODEC_FFMPEG
        directPcmRecoveryFadeIn = false;
# endif
#endif

#ifndef DREAM_EMBEDDED_MINIMAL
        reverb.Init(outputSampleRate, bUseReverbEffect);
#endif

#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
        /* Allocate only the tiny control object here. The task, queues and
           their static storage are activated lazily by the first actual audio
           superframe. During acquisition SDC can change modes several times;
           avoiding zero-job create/delete storms protects the SMP scheduler
           and makes retunes cheaper. */
        if (eAudioCoding == CAudioParam::AC_xHE_AAC)
            asyncAudio = new AudioAsyncState(this);
#endif

        /* With this parameter we define the maximum length of the output
           buffer. The cyclic buffer is only needed if we do a sample rate
           correction due to a difference compared to the transmitter. But for
           now we do not correct and we could stay with a single buffer
           Maybe TODO: sample rate correction to avoid audio dropouts */
        iMaxOutputBlockSize = iMaxLenResamplerOutput;
#ifndef DREAM_NO_EXCEPTIONS
    }
    catch(CInitErr CurErr)
    {
        Parameters.Unlock();

        switch (CurErr.eErrType)
        {
        case ET_ALL:
            /* An init error occurred, do not process data in this module */
            DoNotProcessData = true;
            break;

        case ET_AUDDECODER:
            /* Audio part should not be decoded, set flag */
            DoNotProcessAudDecoder = true;
            break;
        }

        /* In all cases set output size to zero */
        iOutputBlockSize = 0;
    }
#endif
}

int
CAudioSourceDecoder::GetNumCorDecAudio()
{
#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
    if (asyncAudio != nullptr)
        return asyncAudio->correctBlocks.exchange(0);
#endif
    /* Return number of correctly decoded audio blocks. Reset counter
       afterwards */
    const int iRet = iNumCorDecAudio;

    iNumCorDecAudio = 0;

    return iRet;
}

#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
void CAudioSourceDecoder::FlushAsyncAudio()
{
    if (asyncAudio != nullptr)
        asyncAudio->Flush();
}

int CAudioSourceDecoder::DrainAsyncAudio(CVectorEx<_SAMPLE>* output)
{
    if (asyncAudio == nullptr || output == nullptr)
        return 0;
    return asyncAudio->Drain(output);
}
#endif

void
CAudioSourceDecoder::CloseDecoder()
{
#if defined(DREAM_CH32H417) && defined(DREAM_XHE_CODEC_FFMPEG)
    directInputGap = false;
    directNextFrame = directFrameCount = 0;
    directGoodValues = false;
#endif
#if defined(DREAM_ESP32) && defined(DREAM_ESP32_DUAL_CORE_AUDIO)
    if (asyncAudio != nullptr) {
        asyncAudio->Stop();
        delete asyncAudio;
        asyncAudio = nullptr;
    }
#endif
#if defined(DREAM_ESP32) && !defined(DREAM_ESP32_DUAL_CORE_AUDIO)
    if (syncAudioStats.jobs != 0) {
        printf("dream-audio: sync generation jobs=%u good=%u aus=%u produced=%u\n",
               unsigned(syncAudioStats.jobs),
               unsigned(syncAudioStats.goodJobs),
               unsigned(syncAudioStats.accessUnits),
               unsigned(syncAudioStats.producedSamples));
        syncAudioStats = {0, 0, 0, 0, 0, -1};
    }
#endif
    if (codec != nullptr)
        codec->DecClose();
    delete pAudioSuperFrame;
    pAudioSuperFrame = nullptr;
}

#ifdef DREAM_CH32H417
void CAudioSourceDecoder::PrepareForAcquisition()
{
#ifdef DREAM_XHE_CODEC_FFMPEG
    ClearDeferredInput();
    for (auto& frame : directDeferredInput)
        frame.ReleaseStorage();
#endif
    CloseDecoder();
}
#endif
