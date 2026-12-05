/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#include "AudioDeviceSettingsGui.h"

#include <imguiservice.h>
#include <nap/logger.h>
#include <nap/core.h>

#include <imgui/imgui.h>

RTTI_BEGIN_CLASS_NO_DEFAULT_CONSTRUCTOR(nap::audio::AudioDeviceSettingsGui)
		RTTI_CONSTRUCTOR(nap::Core&)
		RTTI_PROPERTY("ShowInputs", &nap::audio::AudioDeviceSettingsGui::mShowInputs, nap::rtti::EPropertyMetaData::Default)
		RTTI_PROPERTY("ShowCPULoad", &nap::audio::AudioDeviceSettingsGui::mShowCPULoad, nap::rtti::EPropertyMetaData::Default)
		RTTI_PROPERTY("SettingsFile", &nap::audio::AudioDeviceSettingsGui::mSettingsFile, nap::rtti::EPropertyMetaData::Default)
		RTTI_PROPERTY("SettingsName", &nap::audio::AudioDeviceSettingsGui::mSettingsName, nap::rtti::EPropertyMetaData::Default)
		RTTI_PROPERTY("HostApiSetting", &nap::audio::AudioDeviceSettingsGui::mHostApiSetting, nap::rtti::EPropertyMetaData::Default)
		RTTI_PROPERTY("InputDeviceSetting", &nap::audio::AudioDeviceSettingsGui::mInputDeviceSetting, nap::rtti::EPropertyMetaData::Default)
		RTTI_PROPERTY("OutputDeviceSetting", &nap::audio::AudioDeviceSettingsGui::mOutputDeviceSetting, nap::rtti::EPropertyMetaData::Default)
		RTTI_PROPERTY("BufferSizeSetting", &nap::audio::AudioDeviceSettingsGui::mBufferSizeSetting, nap::rtti::EPropertyMetaData::Default)
		RTTI_PROPERTY("SampleRateSetting", &nap::audio::AudioDeviceSettingsGui::mSampleRateSetting, nap::rtti::EPropertyMetaData::Default)
RTTI_END_CLASS

namespace nap
{
	namespace audio
	{
		static int getIndexOf(int value, std::vector<int>& list)
		{
			for (auto i = 0; i < list.size(); ++i)
				if (list[i] == value)
					return i;

			return -1;
		}


		static std::string sanitizeDeviceName(const std::string& deviceName)
		{
			auto names = utility::splitString(deviceName, ':');
			std::string trimmedName;
			assert(names.size() > 0);
			if (names.size() > 1)
				trimmedName = names.back();
			else
				trimmedName = deviceName;
			utility::trim(trimmedName);
			return trimmedName;
		}


		AudioDeviceSettingsGui::AudioDeviceSettingsGui(Core& core)
		{
			mAudioService = core.getService<RtAudioService>();
			mGuiService = core.getService<IMGuiService>();
		}


		bool AudioDeviceSettingsGui::init(utility::ErrorState &errorState)
		{
			// Init drivers (those are precompiled so this is a one-off
			auto& apis = mAudioService->getHostApis();
			for (int i = 0; i < apis.size(); ++i)
			{
				DriverInfo driver;
				driver.mName = RtAudio::getApiDisplayName(apis[i]);
				driver.mApi = apis[i];
				mDrivers.emplace_back(driver);
			}

			// Close the audio stream
			if (mAudioService->isOpened())
			{
				if (mAudioService->isActive())
				{
					auto result = mAudioService->stop(errorState);
					assert(result == true);
				}

				auto result = mAudioService->closeStream(errorState);
				assert(result == true);
			}

			mAudioService->availableDevicesChanged.connect(mAvailableDevicesChangedSlot);

			auto settings = mAudioService->getDeviceSettings();
			if (mSettingsFile != nullptr)
			{
				mSettingGroup = mSettingsFile->getRoot().getOrCreateGroup(mSettingsName);
				readFromSettings(settings);
			}

			// Restart the audio stream
			if (mAudioService->openStream(settings, errorState))
				mAudioService->start(errorState);

			for (int i = 0; i < mDrivers.size(); ++i)
				if (mDrivers[i].mApi == mAudioService->getCurrentHostApi())
					mDriverSelection = i;

			pollAvailableDevices(mDrivers);

			auto& driver = mDrivers[mDriverSelection];
			for (auto i = 0; i < driver.mInputDevices.size(); ++i)
				if (driver.mInputDevices[i].mID == mAudioService->getCurrentInputDeviceId())
					mInputDeviceSelection = i;
			for (auto i = 0; i < driver.mOutputDevices.size(); ++i)
				if (driver.mOutputDevices[i].mID == mAudioService->getCurrentOutputDeviceId())
					mOutputDeviceSelection = i;

			mBufferSizeIndex = getIndexOf(mAudioService->getCurrentBufferSize(), mBufferSizes);
			updateSupportedSampleRates();
			mSupportedSampleRateIndex = getIndexOf(int(mAudioService->getNodeManager().getSampleRate()), mSupportedSampleRates);

			if (mSettingGroup != nullptr)
				writeToSettings();

			mErrorMessage = errorState.toString();

			return true;
		}


		void AudioDeviceSettingsGui::drawGui(bool showInputs, bool showOutputs)
		{
			bool change = false;
			auto settings = mAudioService->getDeviceSettings();

			// Combo box with all available drivers
			int comboIndex = mDriverSelection + 1;
			change = ImGui::Combo("Driver", &comboIndex, [](void* data, int index, const char** out_text)
			{
				auto* drivers = static_cast<std::vector<DriverInfo>*>(data);
				if (index == 0)
					*out_text = "No Driver";
				else
					*out_text = drivers->at(index - 1).mName.c_str();
				return true;
			}, &mDrivers, mDrivers.size() + 1);
			mDriverSelection = comboIndex - 1;

			if (mDriverSelection >= 0)
			{
				// driver has changed
				if (change)
				{
					mInputDeviceSelection = -1;
					mOutputDeviceSelection = -1;

					mSupportedSampleRates.clear();
					mSupportedSampleRateIndex = -1;

					mBufferSizeIndex = getIndexOf(mAudioService->getCurrentBufferSize(), mBufferSizes);
					if (mBufferSizeIndex < 0)
						mBufferSizeIndex = 0;

					mAudioService->selectApi(mDrivers[mDriverSelection].mApi);
					pollAvailableDevices(mDrivers);
				}

				assert(mDriverSelection < mDrivers.size());
				
				// Combo box with all input devices for the chosen driver
				if (showInputs)
					change = drawInputComboBox() | change;

				// Combo box with all output devices for the chosen driver
				if (showOutputs)
					change = drawOutputComboBox() | change;

				// Combo box for sample rate and buffersize
				if (!mSupportedSampleRates.empty())
					change = ImGui::Combo("Sample Rate", &mSupportedSampleRateIndex, mSupportedSampleRateNames.data(), mSupportedSampleRates.size()) || change;
				change = ImGui::Combo("Buffer Size", &mBufferSizeIndex, mBufferSizeNames, mBufferSizes.size()) || change;
			}
			
			// A change in settings has occurred, close (& open) audio stream
			if (change)
			{
				utility::ErrorState error_state;
				restartAudioDevice(error_state);
				mErrorMessage = error_state.toString();
			}
		}
		
		
		void AudioDeviceSettingsGui::drawOutputGui()
		{
			utility::ErrorState error_state;
			
			if (drawOutputComboBox())
			{
				// A change in settings has occurred, close (& open) audio stream
				utility::ErrorState error_state;
				restartAudioDevice(error_state);
				mErrorMessage = error_state.toString();
			}
		}


		void AudioDeviceSettingsGui::drawCPULoad()
		{
			int cpu = mAudioService->getCPULoad() * 100;
			std::string text = "CPU " + std::to_string(cpu) + "%";
			ImGui::Text(text.c_str());
		}


		void AudioDeviceSettingsGui::drawInputGui()
		{
			utility::ErrorState error_state;
				
			if (drawInputComboBox())
			{
				// A change in settings has occurred, close (& open) audio stream
				utility::ErrorState error_state;
				restartAudioDevice(error_state);
				mErrorMessage = error_state.toString();
			}
		}

		
		void AudioDeviceSettingsGui::drawErrors()
		{
			if (!mErrorMessage.empty())
				ImGui::TextColored(mGuiService->getPalette().mHighlightColor4, mErrorMessage.c_str());
		}

		
		bool AudioDeviceSettingsGui::drawInputComboBox()
		{
			if (mDriverSelection < 0)
			{
				ImGui::TextColored(mGuiService->getPalette().mHighlightColor4, "Audio driver not enabled.");
				return false;
			}

			bool change = false;
			
			// Update inputs
			mHasInputs = !mDrivers[mDriverSelection].mInputDevices.empty();
			
			// Combo box with all input devices for the chosen driver
			if (mHasInputs)
			{
				int comboIndex = mInputDeviceSelection + 1;
				change = ImGui::Combo("Input Device", &comboIndex, [](void* data, int index, const char** out_text)
									  {
					auto* devices = static_cast<std::vector<DeviceInfo>*>(data);
					if(index == 0)
						*out_text = "No Device";
					else
						*out_text = devices->at(index - 1).mDisplayName.c_str();
					return true;
				}, &mDrivers[mDriverSelection].mInputDevices, mDrivers[mDriverSelection].mInputDevices.size() + 1);
				mInputDeviceSelection = comboIndex - 1;
			}
			
			return change;
		}
		
		
		bool AudioDeviceSettingsGui::drawOutputComboBox()
		{
			if (mDriverSelection < 0)
			{
				ImGui::TextColored(mGuiService->getPalette().mHighlightColor4, "Audio driver not enabled.");
				return false;
			}

			// Combo box with all output devices for the chosen driver
			int comboIndex = mOutputDeviceSelection + 1;
			bool change = ImGui::Combo("Output Device", &comboIndex, [](void* data, int index, const char** out_text)
			{
				auto* devices = static_cast<std::vector<DeviceInfo>*>(data);
				if(index == 0)
					*out_text = "No Device";
				else
					*out_text = devices->at(index - 1).mDisplayName.c_str();
				return true;
			}, &mDrivers[mDriverSelection].mOutputDevices, mDrivers[mDriverSelection].mOutputDevices.size() + 1);
			mOutputDeviceSelection = comboIndex - 1;

			return change;
		}

		
		bool AudioDeviceSettingsGui::restartAudioDevice(utility::ErrorState& errorState)
		{
			if (mDriverSelection < 0 && mAudioService->isOpened() && mAudioService->isActive())
			{
				// No driver selected
				mAudioService->stop(errorState);
				return true;
			}
			
			auto settings = mAudioService->getDeviceSettings();

			// apply settings
			DeviceInfo* inputDevice = nullptr;
			DeviceInfo* outputDevice = nullptr;
			DriverInfo& driver = mDrivers[mDriverSelection];
			if (mInputDeviceSelection >= 0)
				inputDevice = &driver.mInputDevices[mInputDeviceSelection];
			if (mOutputDeviceSelection >= 0)
				outputDevice = &driver.mOutputDevices[mOutputDeviceSelection];

			settings.mHostApi = mDrivers[mDriverSelection].mName;
			settings.mOutputDevice = outputDevice != nullptr ? outputDevice->mName : "";
			settings.mInputDevice = inputDevice != nullptr ? inputDevice->mName : "";
			settings.mDisableInput = inputDevice == nullptr;
			settings.mBufferSize = mBufferSizes[mBufferSizeIndex];
			settings.mInternalBufferSize = mBufferSizes[mBufferSizeIndex];
			if (mSupportedSampleRateIndex < 0)
				mSupportedSampleRateIndex = 0;
			if (!mSupportedSampleRates.empty())
			{
				if (mSupportedSampleRateIndex >= mSupportedSampleRates.size())
					mSupportedSampleRateIndex = 0;
				settings.mSampleRate = mSupportedSampleRates[mSupportedSampleRateIndex];
			}
			else
				settings.mSampleRate = mSampleRates[0]; // We assume here that 44.1kHz is almost always supported as a default

			settings.mHostApi = mDriverSelection >= 0 ? mDrivers[mDriverSelection].mName : "";

			if (mAudioService->isOpened())
			{
				if (mAudioService->isActive())
				{
					auto result = mAudioService->stop(errorState);
					assert(result == true);
				}
				
				auto result = mAudioService->closeStream(errorState);
				assert(result == true);
			}

			updateSupportedSampleRates(); // Call this while audio stream is stopped and closed.
			if (mSupportedSampleRates.empty())
			{
				errorState.fail("No supported sample rates found.");
				return false;
			}
			if (!isSampleRateSupported(settings.mSampleRate))
			{
				mSupportedSampleRateIndex = 0;
				settings.mSampleRate = mSupportedSampleRates[mSupportedSampleRateIndex];
			}

			if (outputDevice == nullptr)
				return true;

			if (!mAudioService->openStream(settings, errorState))
				return false;

			if (!mAudioService->start(errorState))
				return false;

			if (mSettingGroup != nullptr)
				writeToSettings();

			return true;

		}


		void AudioDeviceSettingsGui::updateSupportedSampleRates()
		{
			mSupportedSampleRates.clear();
			mSupportedSampleRateNames.clear();

			if (mDriverSelection < 0)
				return;

			int inputDeviceID = -1;
			int outputDeviceID = -1;

			if (mInputDeviceSelection >= 0)
			{
				auto inputDevice = &mDrivers[mDriverSelection].mInputDevices[mInputDeviceSelection];
				inputDeviceID = inputDevice->mID;
			}

			if (mOutputDeviceSelection >= 0)
			{
				auto outputDevice = &mDrivers[mDriverSelection].mOutputDevices[mOutputDeviceSelection];
				outputDeviceID = outputDevice->mID;
			}

			assert(mSampleRates.size() == mSampleRateNames.size());
			for (int i = 0; i < mSampleRates.size(); i++)
			{
				if (mAudioService->isFormatSupported(inputDeviceID, outputDeviceID, mSampleRates[i]))
				{
					mSupportedSampleRates.push_back(mSampleRates[i]);
					mSupportedSampleRateNames.push_back(mSampleRateNames[i]);
				}
			}
		}


		bool AudioDeviceSettingsGui::isSampleRateSupported(int sampleRate) const
		{
			auto it = std::find(mSupportedSampleRates.begin(), mSupportedSampleRates.end(), sampleRate);
			return it != mSupportedSampleRates.end();
		}


		void AudioDeviceSettingsGui::pollAvailableDevices(DriverList& drivers)
		{
			mInputDeviceSelection = -1;
			mOutputDeviceSelection = -1;

			auto& driverInfo = drivers[mDriverSelection];
			driverInfo.mInputDevices.clear();
			driverInfo.mOutputDevices.clear();

			auto devices = mAudioService->getDevices();
			for (auto deviceIndex = 0; deviceIndex < devices.size(); deviceIndex++)
			{
				auto& device = devices[deviceIndex];
				if (mHasInputs)
				{
					DeviceInfo deviceInfo;
					deviceInfo.mID = devices[deviceIndex].ID;
					if (device.inputChannels > 0)
					{
						if (deviceInfo.mID == mAudioService->getCurrentInputDeviceId())
							mInputDeviceSelection = driverInfo.mInputDevices.size();

						deviceInfo.mChannelCount = device.inputChannels;
						deviceInfo.mName = device.name;
						deviceInfo.mDisplayName = sanitizeDeviceName(device.name) + " (" + std::to_string(deviceInfo.mChannelCount) + " inputs)";
						driverInfo.mInputDevices.push_back(deviceInfo);
					}
				}

				if (device.outputChannels > 0)
				{
					DeviceInfo deviceInfo;
					deviceInfo.mID = devices[deviceIndex].ID;
					if (deviceInfo.mID == mAudioService->getCurrentOutputDeviceId())
						mOutputDeviceSelection = driverInfo.mOutputDevices.size();

					deviceInfo.mChannelCount = device.outputChannels;
					deviceInfo.mName = device.name;
					deviceInfo.mDisplayName = sanitizeDeviceName(device.name) + " (" + std::to_string(deviceInfo.mChannelCount) + " outputs)";
					driverInfo.mOutputDevices.push_back(deviceInfo);
				}
			}
		}


		void AudioDeviceSettingsGui::onAvailableDevicesChanged(RtAudioService&)
		{
			pollAvailableDevices(mDrivers);
		}


		void AudioDeviceSettingsGui::readFromSettings(AudioDeviceSettings& settings)
		{
			auto hostApi = mSettingGroup->get<std::string>(mHostApiSetting);
			if (hostApi != nullptr)
				settings.mHostApi = hostApi->mValue;

			auto inputDevice = mSettingGroup->get<std::string>(mInputDeviceSetting);
			if (inputDevice != nullptr)
				settings.mInputDevice = inputDevice->mValue;

			auto outputDevice = mSettingGroup->get<std::string>(mOutputDeviceSetting);
			if (outputDevice != nullptr)
				settings.mOutputDevice = outputDevice->mValue;

			auto bufferSize = mSettingGroup->get<int>(mBufferSizeSetting);
			if (bufferSize != nullptr)
			{
				settings.mBufferSize = bufferSize->mValue;
				settings.mInternalBufferSize = bufferSize->mValue;
			}

			auto sampleRate = mSettingGroup->get<int>(mSampleRateSetting);
			if (sampleRate != nullptr)
				settings.mSampleRate = sampleRate->mValue;
		}


		void AudioDeviceSettingsGui::writeToSettings()
		{
			auto& driver = mDrivers[mDriverSelection];
			mSettingGroup->getOrCreate<std::string>(mHostApiSetting, "")->mValue = driver.mName;
			mSettingGroup->getOrCreate<std::string>(mInputDeviceSetting, "")->mValue = mInputDeviceSelection >= 0 ? driver.mInputDevices[mInputDeviceSelection].mName : "";
			mSettingGroup->getOrCreate<std::string>(mOutputDeviceSetting, "")->mValue = mOutputDeviceSelection >= 0 ? driver.mOutputDevices[mOutputDeviceSelection].mName : "";
			mSettingGroup->getOrCreate<int>(mBufferSizeSetting, 0)->mValue = mBufferSizeIndex >= 0 ? mBufferSizes[mBufferSizeIndex] : 0;
			mSettingGroup->getOrCreate<int>(mSampleRateSetting, 0)->mValue = mSupportedSampleRateIndex >= 0 ? mSupportedSampleRates[mSupportedSampleRateIndex] : 0;
		}


		void AudioDeviceSettingsGui::draw()
		{
			drawGui(mShowInputs);
			if (mShowCPULoad)
				drawCPULoad();
			drawErrors();
		}

	}
}
