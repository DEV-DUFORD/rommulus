.PHONY: test-core test-core-live cores-sim cores-device cores-tvos-sim cores-tvos-device fetch-tvos-webrtc project build-sim test-sim build-tvos-sim test-tvos-sim clean

SIM_DEVICE ?= iPhone 18 Pro
TV_SIM_DEVICE ?= Apple TV 4K (4th generation)

test-core:
	cd Packages/RomMulusCore && swift test

test-core-live:
	cd Packages/RomMulusCore && ROMM_LIVE_TEST=1 swift test

cores-sim:
	./scripts/build-ios-cores.sh simulator

cores-device:
	./scripts/build-ios-cores.sh device

cores-tvos-sim:
	./scripts/build-tvos-cores.sh simulator

cores-tvos-device:
	./scripts/build-tvos-cores.sh device

fetch-tvos-webrtc:
	./scripts/fetch-tvos-webrtc.sh

project:
	xcodegen generate --spec project.yml

build-sim: cores-sim project
	xcodebuild -project RomMulus.xcodeproj \
		-scheme RomMulus \
		-configuration Debug \
		-sdk iphonesimulator \
		-destination 'platform=iOS Simulator,name=$(SIM_DEVICE)' \
		CODE_SIGNING_ALLOWED=NO \
		build

test-sim: cores-sim project
	xcodebuild -project RomMulus.xcodeproj \
		-scheme RomMulus \
		-configuration Debug \
		-sdk iphonesimulator \
		-destination 'platform=iOS Simulator,name=$(SIM_DEVICE)' \
		CODE_SIGNING_ALLOWED=NO \
		test

build-tvos-sim: cores-tvos-sim fetch-tvos-webrtc project
	xcodebuild -project RomMulus.xcodeproj \
		-scheme RomMulusTV \
		-configuration Debug \
		-sdk appletvsimulator \
		-destination 'platform=tvOS Simulator,name=$(TV_SIM_DEVICE)' \
		CODE_SIGNING_ALLOWED=NO \
		build

test-tvos-sim: cores-tvos-sim fetch-tvos-webrtc project
	xcodebuild -project RomMulus.xcodeproj \
		-scheme RomMulusTV \
		-configuration Debug \
		-sdk appletvsimulator \
		-destination 'platform=tvOS Simulator,name=$(TV_SIM_DEVICE)' \
		CODE_SIGNING_ALLOWED=NO \
		test

clean:
	rm -rf build Native/prebuilt RomMulus.xcodeproj
