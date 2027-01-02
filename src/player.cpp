#include "SD.h"

#include "AudioTools.h"
#include "AudioTools/AudioCodecs/CodecMP3Helix.h"
#include "AudioTools/Communication/A2DPStream.h"
#include "AudioTools/CoreAudio/ResampleStream.h"
#include "esp_avrc_api.h"

#include "main.h"

#include <vector>

File playingFile;
std::vector<std::string> libraryPaths;

Pipeline pipeline;
const int bufferProcessedSize = 1024 * 16;
BufferRTOS<uint8_t> bufferProcessed(0);
QueueStream<uint8_t> streamProcessed(bufferProcessed);

MP3DecoderHelix helix;
EncodedAudioStream decoder(&helix);
ResampleStream resampler;
VolumeStream volume;
BluetoothA2DPSource a2dpSource;
StreamCopy copySongToPipeline(pipeline, playingFile, 1024*6);

static TaskHandle_t taskHandleAudio = NULL;
static TaskHandle_t taskHandleAudioControl = NULL;

bool playing = false;

SemaphoreHandle_t mutexPlayingFile;

int32_t a2dpAudioCallback(uint8_t* data, int32_t size) {
    if(streamProcessed.available() == 0) {
        // return nothing to prevent blocking
        memset(data, 0, size);
        return size;
    }

    int32_t result = streamProcessed.readBytes((uint8_t*)data, size);
    if(result < size) {
        memset(data + result, 0, size-result);
    }

    // do not put delay here
    return(size);
}



void setupPipeline() {
    auto rcfg = resampler.defaultConfig();
    rcfg.to_sample_rate = 44100;
    resampler.begin(rcfg);

    // resize for psram?
    bufferProcessed.resize(bufferProcessedSize);
    streamProcessed.begin();

    pipeline.add(decoder);
    pipeline.add(resampler);
    pipeline.add(volume);
    pipeline.setOutput(streamProcessed);
    pipeline.begin();
}

void test() {

}

void setupA2DP() {
    a2dpSource.set_auto_reconnect(true, 1);
    a2dpSource.set_volume(64);
    a2dpSource.set_data_callback(a2dpAudioCallback);
    
    // a2dpSource.set_avrc_passthru_command_callback(avrcCallback);
        
    a2dpSource.start();
    // a2dpSource.start("SRS-X11");
    // a2dpSource.start("hachiware - Find My");

    // while(!a2dpSource.is_connected()) {
    //     Serial.print(".");
    //     delay(1000);
    // }
}

void parseMetadata() {
    // playingFile.seek(0);

    //id3v2
    char header[10];
    playingFile.readBytes(header, 10);

    if(memcmp(header, "ID3", 3) != 0) {
        return;
    }
    int id3v2size = (header[6] << 21) | (header[7] << 14) | (header[8] << 7) | header[9];
    Serial.println(id3v2size);
    playingFile.seek(id3v2size);
}

// takes new path, reopen if mutex is available
void changePlayingFile(const std::string& path) {
    if(xSemaphoreTake(mutexPlayingFile, portMAX_DELAY) == pdTRUE) {
        if(SD.exists(path.c_str())) {
            playingFile.close();

            // NEED TO SET VOLUME TO 0 then back to 1 after because garbage leaks through 
            volume.setVolume(0);
            pipeline.end();
            bufferProcessed.reset();
            
            playingFile = SD.open(path.c_str());
            parseMetadata();

            setupPipeline();
            
            xSemaphoreGive(mutexPlayingFile);
            volume.setVolume(1);
        } else {
            Serial.println("path not found");
        }
    }
    
}

void seekPlayingFile(const uint32_t pos) {
    if(xSemaphoreTake(mutexPlayingFile, portMAX_DELAY) == pdTRUE) {
        playingFile.seek(pos);

        xSemaphoreGive(mutexPlayingFile);
    }
}

uint32_t getPlayingFilePosition() {
    if(xSemaphoreTake(mutexPlayingFile, portMAX_DELAY) == pdTRUE) {
        uint32_t position = playingFile.position();
        xSemaphoreGive(mutexPlayingFile);
        return position;
    }
    return 0;
}


IRAM_ATTR void taskAudio(void *param) {
    while(1) {
        if(playing && a2dpSource.is_connected()) {
            if(xSemaphoreTake(mutexPlayingFile, portMAX_DELAY) == pdTRUE) {
                int bytesRead = copySongToPipeline.copy();
                
                xSemaphoreGive(mutexPlayingFile);

                if(bytesRead == 0) {
                    Serial.println("finished song.");
                    playing = false;
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(1));
    }
    vTaskDelete(NULL);
}

void setupPlayer() {
    mutexPlayingFile = xSemaphoreCreateMutex();

    xTaskCreatePinnedToCore(taskAudio, "taskAudio", 1024*8, NULL, 15, &taskHandleAudio, 1);
   
    setupPipeline();
    setupA2DP();
}


