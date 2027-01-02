#include "Arduino.h"
#include "SD.h"
#include "SPI.h"

#include <AudioTools.h>
#include <AudioTools/Concurrency/RTOS.h>

#include <array>

#include "main.h"
#include "display.h"
#include "player.h"

uint8_t buttonOnePin = 34;
uint8_t buttonTwoPin = 39;
uint8_t rotaryAPin = 26;
uint8_t rotaryBPin = 25;

uint8_t SDselect = 4;

static TaskHandle_t taskHandleInput = NULL;

uint8_t displayScreen = 0; // 0 == menu, 1 == control

menuNode root = menuNode("root");
menuNode lib = menuNode("library");
menuNode settings = menuNode("settings");
menuNode bluetooth = menuNode("connections");
menuNode test = menuNode("test");
menuNode* menuNodeCurrent = &root;

menuNode menuNodeTop = menuNode("↑");
menuNode menuNodeBottom = menuNode("↓");

std::vector<std::array<int, 2>> menuHistory; // page num, focused index


uint8_t menuFocusedIndex = 0;
uint8_t menuNodePage = 0;
uint8_t nodesPerPage = 16;

int controlFocusedIndex = 0;
int controlPosition[2] = {40, 300};
//maps selection index to screen position
	int controlFocusedPosition[9][2] = {
	{controlPosition[0] + 32*2, controlPosition[1]},
	{controlPosition[0] + 32*3, controlPosition[1]},
	{controlPosition[0] + 32*4, controlPosition[1]},
	{controlPosition[0] + 32*4, controlPosition[1] + 32},
	{controlPosition[0] + 32*3, controlPosition[1] + 32},
	{controlPosition[0] + 32*1, controlPosition[1] + 32},
	{controlPosition[0] + 32*0, controlPosition[1] + 32},
	{controlPosition[0] + 32*0, controlPosition[1]},
	{controlPosition[0] + 32*1, controlPosition[1]},
};

std::vector<menuNode*> menuVisibleNodes(16);

void setVisibleNodes() {
	menuNode* top = menuNodeCurrent->child;
	menuVisibleNodes.clear();

	Serial.print("menupage"); Serial.println(menuNodePage);

	int skipCount = 0;
	if(menuNodePage > 0) {
		skipCount = 15 + (menuNodePage - 1) * 14;
	}

	for(int i = 0; i < skipCount && top != nullptr; i++) {
		top = top->next;
	}

	if(!top) return;

	Serial.println(skipCount);

	for(int i = 0; i < 16; i++) {
		if(!top) break;
		if(i == 0 && menuNodePage > 0) {
			// add top button
			menuVisibleNodes.push_back(&menuNodeTop);
		} else if(i == 15 && top != nullptr && top->next != nullptr) {
			// add bottom button
			menuVisibleNodes.push_back(&menuNodeBottom);
		} else {
			menuVisibleNodes.push_back(top);
			top = top->next;
		}
	}
	
}

void libraryScan(const std::string path, int depth = 0, menuNode* node = &lib) {
    File dir = SD.open(path.c_str());
    File next = dir.openNextFile();
    while(next) {

        if(next.isDirectory()) {
            if(depth < 3) {
				menuNode* nextNode = new menuNode(next.name());
				node->addChild(nextNode);
				libraryScan(static_cast<std::string>(next.path()), depth + 1, nextNode);
			}
        } else {
            std::string name = next.name();
            size_t len = name.length();
            if(len >= 4) {
                std::string extension = name.substr(len - 4, 4);
                for(int i = 0; i < 4; i++) {
                    extension[i] = std::tolower(extension[i]);
                }
                if(extension == ".mp3") {
					menuNode* song = new menuNode(name.c_str());
					song->setPath(next.path());
					node->addChild(song);
					
                    libraryPaths.push_back(next.path());
                    Serial.println(next.path());
                }
            }
        }

        next.close();
        next = dir.openNextFile();
    }
    dir.close();
}

bool bruh(const char* ssid, esp_bd_addr_t address, int rssi){
	return false;
}

bool listSSID(const char* ssid, esp_bd_addr_t address, int rssi){
   	Serial.print("available SSID: "); Serial.println(ssid);

	bool addressExists = false;
	menuNode* next = bluetooth.child;

	while(next != nullptr) {
		if(next->type == menuA2DP && memcmp(next->data[1].data(), address, 6) == 0) {
			addressExists = true;
		}
		next = next->next;
	}

	if(!addressExists) {
		menuNode* newA2DP = new menuNode(ssid);
		newA2DP->type = menuA2DP;
		newA2DP->data.resize(2);
		newA2DP->data[0].assign(ssid, ssid + strlen(ssid)); // store ssid in slot 1
		newA2DP->data[1].assign(address, address + 6);

		bluetooth.addChild(newA2DP);

		Serial.println("new");

		setVisibleNodes();
		char msg[16] = "MENU:PARTIAL";
		xQueueSend(queueDisplay, msg, 0);
	}

   	return false;
}

void taskInput(void* param) {
	TickType_t buttonOneDownTick = 0;
	TickType_t buttonOneUpTick = 0;
	int buttonOneCurr = 1;
	int buttonOnePrev = 1;

	TickType_t buttonTwoDownTick = 0;
	TickType_t buttonTwoUpTick = 0;
	int buttonTwoCurr = 1;
	int buttonTwoPrev = 1;

	TickType_t rotaryTick = 0;
	int rotaryAPrev = 1;
	int rotaryBPrev = 1;
	int rotaryACurr = 1;
	int rotaryBCurr = 1;
	int rotaryInitDirection = 0;

    TickType_t displaySendTick = 0;

	int debounceDelay = 50;
    int displaySendDelay = 600;

	while(true) {
		//button 1
		if(xTaskGetTickCount() >= buttonOneUpTick + debounceDelay) {
			buttonOneCurr = digitalRead(buttonOnePin);
			if(!buttonOneCurr && (buttonOneCurr != buttonOnePrev)) {
				//button 1 down
				buttonOneDownTick = xTaskGetTickCount();
			} else if(buttonOneCurr && (buttonOneCurr != buttonOnePrev)) {
				//button 1 up
				buttonOneUpTick = xTaskGetTickCount();
				size_t heldTicks = buttonOneUpTick - buttonOneDownTick;
				Serial.print("button 1 pressed, held for "); Serial.println(pdTICKS_TO_MS(heldTicks));
				
				if(heldTicks < 1000) {
					if(displayScreen == 0) {
						if(menuNodeCurrent == &bluetooth) {
							a2dpSource.set_ssid_callback(nullptr);
						}

						if(menuNodeCurrent->parent) {
							menuNodeCurrent = menuNodeCurrent->parent;
							menuNodePage = menuHistory.back()[0];
							menuFocusedIndex = menuHistory.back()[1];
							menuHistory.pop_back();
							setVisibleNodes();
							char msg[16] = "MENU:PARTIAL";
							xQueueSend(queueDisplay, msg, 0);
						}

					}

				} else {
					Serial.println("switch screens");
					displayScreen = !displayScreen;
					if(displayScreen) {
						char msg[16] = "CONTROL:PARTIAL";
						xQueueSend(queueDisplay, msg, 0);
					} else {
						char msg[16] = "MENU:PARTIAL";
						xQueueSend(queueDisplay, msg, 0);
					}
				}

				
				
			}
			buttonOnePrev = buttonOneCurr;
		}

		//button 2
		if(xTaskGetTickCount() >= buttonTwoUpTick + debounceDelay) {
			buttonTwoCurr = digitalRead(buttonTwoPin);
			if(!buttonTwoCurr && (buttonTwoCurr != buttonTwoPrev)) {
				//button 2 down
				buttonTwoDownTick = xTaskGetTickCount();
			} else if(buttonTwoCurr && (buttonTwoCurr != buttonTwoPrev)) {
				//button 2 up
				buttonTwoUpTick = xTaskGetTickCount();
				size_t heldTicks = buttonTwoUpTick - buttonTwoDownTick;
				Serial.print("button 2 pressed, held for "); Serial.println(pdTICKS_TO_MS(heldTicks));
				
				if(displayScreen == 0 && menuVisibleNodes.size() > 0) {
					//menu

					if(menuVisibleNodes.at(menuFocusedIndex) == &menuNodeBottom) {
						// down button at bottom
						menuNodePage++;
						menuFocusedIndex = 0;
						setVisibleNodes();
						char msg[16] = "MENU:PARTIAL";
						xQueueSend(queueDisplay, msg, 0);
					} else if(menuVisibleNodes.at(menuFocusedIndex) == &menuNodeTop) {
						// up button at top
						menuNodePage--;
						menuFocusedIndex = 0;
						setVisibleNodes();
						char msg[16] = "MENU:PARTIAL";
						xQueueSend(queueDisplay, msg, 0);
					} else if(menuVisibleNodes.at(menuFocusedIndex) == &bluetooth) {
						menuHistory.push_back({menuNodePage, menuFocusedIndex});
						menuNodeCurrent = menuVisibleNodes.at(menuFocusedIndex);
						menuFocusedIndex = 0;
						setVisibleNodes();
						char msg[16] = "MENU:PARTIAL";

						xQueueSend(queueDisplay, msg, 0);
						// disconnect bt, scan for devices, connect if selected
						playing = false;
						if(a2dpSource.is_connected()) {
							a2dpSource.disconnect();
						}

						a2dpSource.set_auto_reconnect(false);
						a2dpSource.set_ssid_callback(listSSID);
						
					} else if(menuVisibleNodes.at(menuFocusedIndex)->type == menuFolder && menuVisibleNodes.at(menuFocusedIndex)->child){
						// down one depth
						menuHistory.push_back({menuNodePage, menuFocusedIndex});
						menuNodeCurrent = menuVisibleNodes.at(menuFocusedIndex);
						menuFocusedIndex = 0;
						setVisibleNodes();
						char msg[16] = "MENU:PARTIAL";
						xQueueSend(queueDisplay, msg, 0);
					} else if(menuVisibleNodes.at(menuFocusedIndex)->type == menuSong) {
						// clicked on song
						Serial.print("play "); Serial.println(menuVisibleNodes.at(menuFocusedIndex)->data[0].data());
						changePlayingFile(menuVisibleNodes.at(menuFocusedIndex)->data[0].data());
						playing = true;
					} else if(menuVisibleNodes.at(menuFocusedIndex)->type == menuA2DP) {
						uint8_t address[6];
						memcpy(&address, menuVisibleNodes.at(menuFocusedIndex)->data[1].data(), 6);
						a2dpSource.connect_to(address);
					}
				} else if(displayScreen == 1) {
					//control
					if(controlFocusedIndex == 0) {
						// play pause
						playing = !playing;
					} else if(controlFocusedIndex == 3) {
						//volume up
						int newVolume = a2dpSource.get_volume() + 8;
						if(newVolume > 127) {
							a2dpSource.set_volume(127);
						} else {
							a2dpSource.set_volume(newVolume);
						}
						Serial.println(a2dpSource.get_volume());
					} else if(controlFocusedIndex == 4) {
						//volume down
						int newVolume = a2dpSource.get_volume() - 8;
						if(newVolume < 0) {
							a2dpSource.set_volume(0);
						} else {
							a2dpSource.set_volume(newVolume);
						}
						Serial.println(a2dpSource.get_volume());
					}
				}
				
				
			}
			buttonTwoPrev = buttonTwoCurr;
		}

		//rotary encoder
		if(xTaskGetTickCount() >= rotaryTick + debounceDelay) {
			rotaryACurr = digitalRead(rotaryAPin);
			rotaryBCurr = digitalRead(rotaryBPin);

			// set initial rotation direction to verify later
			if(!rotaryACurr && (rotaryACurr != rotaryAPrev)) {
				if(rotaryBCurr) {
				    // Serial.println("rotary cw");
                    rotaryInitDirection = 1;
				} else if(!rotaryBCurr) {
                    // Serial.println("rotary ccw");
                    rotaryInitDirection = 0;
				}
			// only rotate when rotary reaches next step
			} else if(rotaryACurr && (rotaryACurr == rotaryBCurr)) {
				if(rotaryBCurr != rotaryBPrev && rotaryInitDirection) {
				    // Serial.println("rotary cw");
					if(displayScreen == 0) {
						if(menuFocusedIndex != menuVisibleNodes.size() - 1) {
							menuFocusedIndex++;
							rotaryTick = xTaskGetTickCount();
						}

					} else if(displayScreen == 1) {
						if(controlFocusedIndex == 8) {
							controlFocusedIndex = 0;
						} else {
							controlFocusedIndex++;
						}
						rotaryTick = xTaskGetTickCount();
					}

					
				} else if(rotaryACurr != rotaryAPrev && !rotaryInitDirection) {
                    // Serial.println("rotary ccw");
					if(displayScreen == 0) {
						if(menuFocusedIndex != 0) {
							menuFocusedIndex--;
							rotaryTick = xTaskGetTickCount();
						}  

					} else if(displayScreen == 1) {
						if(controlFocusedIndex == 0) {
							controlFocusedIndex = 8;
						} else {
							controlFocusedIndex--;
						}
						rotaryTick = xTaskGetTickCount();
					} 
				}
			}

			rotaryAPrev = rotaryACurr;
			rotaryBPrev = rotaryBCurr;
		}

        // only update screen if displaySendDelay amount of time passed and rotary spun since last update
        if(xTaskGetTickCount() >= displaySendTick + displaySendDelay && rotaryTick > displaySendTick) {
			switch(displayScreen) {
				case 0: {
					char msg[16] = "MENU:CURSOR";
					xQueueSend(queueDisplay, msg, 0);
					break;
				}
				case 1: {
					char msg[16] = "CONTROL:PARTIAL";
					xQueueSend(queueDisplay, msg, 0);
					break;
				}
				default: {
					break;
				}
			} 
			
            displaySendTick = xTaskGetTickCount();
        }

		vTaskDelay(pdMS_TO_TICKS(1));
	}
	vTaskDelete(NULL);
}

void setup() {
    Serial.begin(115200);
	AudioToolsLogger.begin(Serial, AudioToolsLogLevel::Info);
    SPI.begin(5, 21, 19, 4);

	if(!SD.begin(SDselect)) {
		Serial.println("Error during SD.");
		return;
	}

    //display 
    setupDisplay();


    //inputs
    pinMode(buttonOnePin, INPUT);
	pinMode(buttonTwoPin, INPUT);
	pinMode(rotaryAPin, INPUT_PULLUP);
	pinMode(rotaryBPin, INPUT_PULLUP);
    xTaskCreatePinnedToCore(taskInput, "taskInput", 1024*3, NULL, 15, &taskHandleInput, 0);

	//menu nodes and library
    root.addChild(&lib);
    root.addChild("playlists");
    root.addChild(&settings);
	settings.addChild(&bluetooth);

	menuNodeTop.type = menuButton;
	menuNodeBottom.type = menuButton;

	// root.addChild(&test);
	test.addChild("item 1");
	test.addChild("item 2");
	test.addChild("item 3");
	test.addChild("item 4");
	test.addChild("item 5");
	test.addChild("item 6");
	test.addChild("item 7");
	test.addChild("item 8");
	test.addChild("item 9");
	test.addChild("item 10");
	test.addChild("item 11");
	test.addChild("item 12");
	test.addChild("item 13");
	test.addChild("item 14");
	test.addChild("item 15");
	test.addChild("item 16");
	test.addChild("item 17");
	test.addChild("item 18");
	test.addChild("item 19");
	test.addChild("item 20");


	char msgs[16] = "STATUS:LIB";
    xQueueSend(queueDisplay, msgs, 0);


	libraryScan("/lib");
	// a2dpSource.set_ssid_callback(listSSID);
	// a2dpSource.start();

	setVisibleNodes();

	char msg[16] = "MENU:PARTIAL";
    xQueueSend(queueDisplay, msg, 0);

	setupPlayer();


}

void loop() {
    
}

