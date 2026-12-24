/*
  ==============================================================================

    This file contains the basic framework code for a JUCE plugin editor.

  ==============================================================================
*/

#include "PluginEditor.h"
#include "PluginProcessor.h"

static int bgWidth = 6140;
static int bgHeight = 1503;
static float scaleFactor = 5;
static int uiWidth = bgWidth / scaleFactor;
static int uiHeight = bgHeight / scaleFactor;

//==============================================================================
RdPiano_juceAudioProcessorEditor::RdPiano_juceAudioProcessorEditor(
    RdPiano_juceAudioProcessor &p)
    : AudioProcessorEditor(&p), audioProcessor(p)
// , midiMessageTimer(*this)
{
  addAndMakeVisible(lcd);

  addAndMakeVisible(buttonMks20);
  addAndMakeVisible(buttonMk80);
  addAndMakeVisible(button1);
  addAndMakeVisible(button2);
  addAndMakeVisible(button3);
  addAndMakeVisible(button4);
  addAndMakeVisible(button5);
  addAndMakeVisible(button6);
  addAndMakeVisible(button7);
  addAndMakeVisible(button8);
  addAndMakeVisible(buttonTune);
  addAndMakeVisible(buttonChorusOnOff);
  addAndMakeVisible(buttonChorusParams);
  addAndMakeVisible(buttonTremoloOnOff);
  addAndMakeVisible(buttonTremoloParams);
  addAndMakeVisible(buttonEfxOnOff);
  addAndMakeVisible(buttonEfxParams);
  buttonMks20.addListener(this);
  buttonMk80.addListener(this);
  button1.addListener(this);
  button2.addListener(this);
  button3.addListener(this);
  button4.addListener(this);
  button5.addListener(this);
  button6.addListener(this);
  button7.addListener(this);
  button8.addListener(this);
  buttonTune.addListener(this);
  buttonChorusOnOff.addListener(this);
  buttonChorusParams.addListener(this);
  buttonTremoloOnOff.addListener(this);
  buttonTremoloParams.addListener(this);
  buttonEfxOnOff.addListener(this);
  buttonEfxParams.addListener(this);

  addAndMakeVisible(alphaDial);
  alphaDial.setLookAndFeel(&knobLF);
  alphaDial.setSliderStyle(juce::Slider::RotaryVerticalDrag);
  alphaDial.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
  alphaDial.setRange(-1, 1);
  alphaDial.addListener(this);

  addAndMakeVisible(volumeSlider);
  volumeSlider.setSliderStyle(juce::Slider::LinearVertical);
  volumeSlider.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
  volumeSlider.setRange(0, 1);
  volumeSlider.addListener(this);
  volumeSlider.setAlpha(0);

  setResizeLimits(uiWidth, uiHeight, uiWidth, uiHeight);
  setSize(uiWidth, uiHeight);

  updateValues();
  p.addChangeListener(this);
}

RdPiano_juceAudioProcessorEditor::~RdPiano_juceAudioProcessorEditor() {
  if (gestureParam)  // closed mid-drag: close the gesture for the host
    gestureParam->endChangeGesture();
  alphaDial.setLookAndFeel(nullptr);
  audioProcessor.removeChangeListener(this);
}

void RdPiano_juceAudioProcessorEditor::resized() {
  float sfC = (float)bgWidth / getBounds().getWidth();

  lcd.setScale(sfC);
  lcd.setBounds((1984 + 60) / sfC, (272 + 50) / sfC, (4 + 1394 - 60 * 2) / sfC,
                (4 + 309 - 40 * 2) / sfC);

  buttonMks20.setBounds(2602 / sfC, 806 / sfC, 248 / sfC, 248 / sfC);
  buttonMk80.setBounds(2602 / sfC, 1068 / sfC, 248 / sfC, 248 / sfC);
  button1.setBounds(1504 / sfC, 806 / sfC, 250 / sfC, 248 / sfC);
  button2.setBounds(1764 / sfC, 806 / sfC, 248 / sfC, 248 / sfC);
  button3.setBounds(2024 / sfC, 806 / sfC, 248 / sfC, 248 / sfC);
  button4.setBounds(2284 / sfC, 806 / sfC, 248 / sfC, 248 / sfC);
  button5.setBounds(1504 / sfC, 1068 / sfC, 250 / sfC, 248 / sfC);
  button6.setBounds(1764 / sfC, 1068 / sfC, 248 / sfC, 248 / sfC);
  button7.setBounds(2024 / sfC, 1068 / sfC, 248 / sfC, 248 / sfC);
  button8.setBounds(2284 / sfC, 1068 / sfC, 248 / sfC, 248 / sfC);
  buttonTune.setBounds(669 / sfC, 295 / sfC, 273 / sfC, 273 / sfC);
  buttonChorusOnOff.setBounds(2917 / sfC, 806 / sfC, 248 / sfC, 248 / sfC);
  buttonChorusParams.setBounds(2917 / sfC, 1068 / sfC, 248 / sfC, 248 / sfC);
  buttonTremoloOnOff.setBounds(3229 / sfC, 806 / sfC, 248 / sfC, 248 / sfC);
  buttonTremoloParams.setBounds(3229 / sfC, 1068 / sfC, 248 / sfC, 248 / sfC);
  buttonEfxOnOff.setBounds(3547 / sfC, 806 / sfC, 248 / sfC, 248 / sfC);
  buttonEfxParams.setBounds(3547 / sfC, 1068 / sfC, 248 / sfC, 248 / sfC);

  buttonMks20.position(2598, 800, 257, 258, sfC);
  buttonMk80.position(2598, 1058, 257, 260, sfC);
  button1.position(1478, 800, 290, 260, sfC);
  button2.position(1759, 800, 262, 260, sfC);
  button3.position(2018, 800, 262, 260, sfC);
  button4.position(2279, 800, 262, 260, sfC);
  button5.position(1478, 1058, 290, 260, sfC);
  button6.position(1759, 1058, 262, 260, sfC);
  button7.position(2018, 1058, 262, 260, sfC);
  button8.position(2279, 1058, 262, 260, sfC);
  buttonTune.position(669, 295, 273, 273, sfC);
  buttonChorusOnOff.position(2917, 800, 262, 262, sfC);
  buttonChorusParams.position(2917, 1058, 262, 262, sfC);
  buttonTremoloOnOff.position(3229, 800, 262, 262, sfC);
  buttonTremoloParams.position(3229, 1058, 262, 262, sfC);
  buttonEfxOnOff.position(3547, 800, 262, 262, sfC);
  buttonEfxParams.position(3547, 1058, 262, 262, sfC);

  alphaDial.setBounds(
      (204.564) * (6140 / 311.92) / sfC, (24.061) * (6140 / 311.92) / sfC,
      (39.145) * (6140 / 311.92) / sfC, (39.145) * (6140 / 311.92) / sfC);
  volumeSlider.setBounds(1188 / sfC, 660 / sfC, 100 / sfC, 656 / sfC);
}

void RdPiano_juceAudioProcessorEditor::paint(juce::Graphics &g) {
  float sfC = (float)bgWidth / getBounds().getWidth();

  g.drawImage(juce::ImageCache::getFromMemory(BinaryData::background_png,
                                              BinaryData::background_pngSize),
              getLocalBounds().toFloat());

  // Volume
  float volumeY = 660 / sfC + (1 - *audioProcessor.volume) * (656 - 131) / sfC;
  g.drawImage(juce::ImageCache::getFromMemory(BinaryData::interactable_png,
                                              BinaryData::interactable_pngSize),
              1188 / sfC, volumeY, 100 / sfC, 131 / sfC, 1188, 1179, 100, 131);

  // if (audioProcessor.midiMessageCount != lastMidiMessageCount) {
  //   g.setColour(juce::Colours::greenyellow);
  //   g.fillRect(5197 / sfC, 517 / sfC, 85 / sfC, 38 / sfC);
  //   lastMidiMessageCount = audioProcessor.midiMessageCount;
  //   midiMessageTimer.restart();
  // }
}

void RdPiano_juceAudioProcessorEditor::buttonClicked(juce::Button *button) {
  bool prevTuneMode = tuneMode;
  bool prevChorusRateMode = chorusRateMode;
  bool prevChorusDepthMode = chorusDepthMode;
  bool prevTremoloRateMode = tremoloRateMode;
  bool prevTremoloDepthMode = tremoloDepthMode;
  // bool prevEfxPhaserOnOffMode = efxPhaserOnOffMode;
  bool prevEfxPhaserDepthMode = efxPhaserDepthMode;
  bool prevEfxPhaserRateMode = efxPhaserRateMode;
  const int prevMk80Page = mk80Page;
  // bool prevEfxReverbOnOffMode = efxReverbOnOffMode;
  // // bool prevEfxReverbTypeMode = efxReverbTypeMode;
  // // bool prevEfxReverbBalanceMode = efxReverbBalanceMode;

  tuneMode = false;
  chorusRateMode = false;
  chorusDepthMode = false;
  tremoloRateMode = false;
  tremoloDepthMode = false;
  // efxPhaserOnOffMode = false;
  efxPhaserRateMode = false;
  efxPhaserDepthMode = false;
  mk80Page = 0;
  // efxReverbOnOffMode = false;
  // efxReverbTypeMode = false;
  // efxReverbBalanceMode = false;
  if (button == &buttonMks20) {
    audioProcessor.setCurrentProgram(0);
  } else if (button == &buttonMk80) {
    if (audioProcessor.currentPatch >= 8)
      mk80Page = (prevMk80Page + 1) % 6;  // tone settings, then back
    else
      audioProcessor.setCurrentProgram(8);
    updateValues();
  } else if (button == &button1) {
    audioProcessor.setCurrentProgram(
        0 + (audioProcessor.currentPatch >= 8 ? 8 : 0));
  } else if (button == &button2) {
    audioProcessor.setCurrentProgram(
        1 + (audioProcessor.currentPatch >= 8 ? 8 : 0));
  } else if (button == &button3) {
    audioProcessor.setCurrentProgram(
        2 + (audioProcessor.currentPatch >= 8 ? 8 : 0));
  } else if (button == &button4) {
    audioProcessor.setCurrentProgram(
        3 + (audioProcessor.currentPatch >= 8 ? 8 : 0));
  } else if (button == &button5) {
    audioProcessor.setCurrentProgram(
        4 + (audioProcessor.currentPatch >= 8 ? 8 : 0));
  } else if (button == &button6) {
    audioProcessor.setCurrentProgram(
        5 + (audioProcessor.currentPatch >= 8 ? 8 : 0));
  } else if (button == &button7) {
    audioProcessor.setCurrentProgram(
        6 + (audioProcessor.currentPatch >= 8 ? 8 : 0));
  } else if (button == &button8) {
    audioProcessor.setCurrentProgram(
        7 + (audioProcessor.currentPatch >= 8 ? 8 : 0));
  } else if (button == &buttonTune) {
    tuneMode = !prevTuneMode;
    updateValues();
  } else if (button == &buttonChorusOnOff) {
    setFromUi(audioProcessor.chorusEnabled, !*audioProcessor.chorusEnabled);
    updateValues();
  } else if (button == &buttonChorusParams) {
    if (!prevChorusRateMode && !prevChorusDepthMode)
      chorusRateMode = true;
    else if (prevChorusRateMode)
      chorusDepthMode = true;
    else if (prevChorusDepthMode) {
      chorusRateMode = false;
      chorusDepthMode = false;
    }
    updateValues();
  } else if (button == &buttonTremoloOnOff) {
    setFromUi(audioProcessor.tremoloEnabled, !*audioProcessor.tremoloEnabled);
    updateValues();
  } else if (button == &buttonTremoloParams) {
    if (!prevTremoloRateMode && !prevTremoloDepthMode)
      tremoloRateMode = true;
    else if (prevTremoloRateMode)
      tremoloDepthMode = true;
    else if (prevTremoloDepthMode) {
      tremoloRateMode = false;
      tremoloDepthMode = false;
    }
    updateValues();
  } else if (button == &buttonEfxOnOff) {
    setFromUi(audioProcessor.efxEnabled, !*audioProcessor.efxEnabled);
    updateValues();
  } else if (button == &buttonEfxParams) {
    if (!prevEfxPhaserRateMode && !prevEfxPhaserDepthMode)
      efxPhaserRateMode = true;
    else if (prevEfxPhaserRateMode)
      efxPhaserDepthMode = true;
    else if (prevEfxPhaserDepthMode) {
      efxPhaserRateMode = false;
      efxPhaserDepthMode = false;
    }
    updateValues();
  }
}

void RdPiano_juceAudioProcessorEditor::sliderValueChanged(
    juce::Slider *slider) {
  if (slider == &alphaDial) {
    if (tuneMode) {
      audioProcessor.setMasterTune(alphaDial.getValue() * 32767.0);
    } else if (chorusRateMode) {
      setFromUi(audioProcessor.chorusRate,
                (int)floor((alphaDial.getValue() / 2.0 + 0.5) * 14.0));
      updateValues();
    } else if (chorusDepthMode) {
      setFromUi(audioProcessor.chorusDepth,
                (int)floor((alphaDial.getValue() / 2.0 + 0.5) * 14.0));
      updateValues();
    } else if (tremoloRateMode) {
      setFromUi(audioProcessor.tremoloRate,
                (int)floor((alphaDial.getValue() / 2.0 + 0.5) * 14.0));
      updateValues();
    } else if (tremoloDepthMode) {
      setFromUi(audioProcessor.tremoloDepth,
                (int)floor((alphaDial.getValue() / 2.0 + 0.5) * 14.0));
      updateValues();
    } else if (efxPhaserRateMode) {
      setFromUi(audioProcessor.efxPhaserRate,
                (float)juce::jmin(juce::jmax(alphaDial.getValue(), 0.0), 1.0));
      updateValues();
    } else if (efxPhaserDepthMode) {
      setFromUi(audioProcessor.efxPhaserDepth,
                (float)juce::jmin(juce::jmax(alphaDial.getValue(), 0.0), 1.0));
      updateValues();
    } else if (mk80Page == 5) {
      setFromUi(audioProcessor.mk80Stretch,
                juce::jlimit(0, 2, (int)std::lround((alphaDial.getValue() + 1.0))));
      updateValues();
    } else if (mk80Page > 0) {
      auto *param = (juce::AudioParameterInt *)mk80PageParameter();
      setFromUi(param,
                juce::jlimit(0, 32, (int)std::lround((alphaDial.getValue() + 1.0) * 16.0)));
      updateValues();
    } else {
      audioProcessor.setCurrentProgram((alphaDial.getValue() + 1) * 8);
    }
  } else if (slider == &volumeSlider) {
    setFromUi(audioProcessor.volume, (float)volumeSlider.getValue());
  }
}

// The parameter the dial sets in its current mode (tune and patch selection
// are not host parameters).
juce::AudioProcessorParameter *
RdPiano_juceAudioProcessorEditor::dialParameter() const {
  if (chorusRateMode) return audioProcessor.chorusRate;
  if (chorusDepthMode) return audioProcessor.chorusDepth;
  if (tremoloRateMode) return audioProcessor.tremoloRate;
  if (tremoloDepthMode) return audioProcessor.tremoloDepth;
  if (efxPhaserRateMode) return audioProcessor.efxPhaserRate;
  if (efxPhaserDepthMode) return audioProcessor.efxPhaserDepth;
  return mk80PageParameter();
}

juce::AudioProcessorParameter *
RdPiano_juceAudioProcessorEditor::mk80PageParameter() const {
  switch (mk80Page) {
  case 1: return audioProcessor.mk80Punch;
  case 2: return audioProcessor.mk80Tightness;
  case 3: return audioProcessor.mk80Body;
  case 4: return audioProcessor.mk80Brightness;
  case 5: return audioProcessor.mk80Stretch;
  default: return nullptr;
  }
}

void RdPiano_juceAudioProcessorEditor::sliderDragStarted(juce::Slider *slider) {
  juce::AudioProcessorParameter *param = nullptr;
  if (slider == &volumeSlider)
    param = audioProcessor.volume;
  else if (slider == &alphaDial)
    param = dialParameter();
  if (param) {
    param->beginChangeGesture();
    gestureParam = param;
  }
}

void RdPiano_juceAudioProcessorEditor::sliderDragEnded(juce::Slider *) {
  if (gestureParam) {
    gestureParam->endChangeGesture();
    gestureParam = nullptr;
  }
}

void RdPiano_juceAudioProcessorEditor::visibilityChanged() { updateValues(); }

void RdPiano_juceAudioProcessorEditor::changeListenerCallback(
    juce::ChangeBroadcaster *) {
  updateValues();
}

const char *displayPatchNames[] = {
    "MKS-20           Piano 1          ", "MKS-20           Piano 2          ",
    "MKS-20           Piano 3          ", "MKS-20           Harpsichord      ",
    "MKS-20           Clavi            ", "MKS-20           Vibraphone       ",
    "MKS-20           E-Piano 1        ", "MKS-20           E-Piano 2        ",
    "MK-80            Classic          ", "MK-80            Special          ",
    "MK-80            Blend            ", "MK-80            Contemporary     ",
    "MK-80            A. Piano 1       ", "MK-80            A. Piano 2       ",
    "MK-80            Clavi            ", "MK-80            Vibraphone       "};

void RdPiano_juceAudioProcessorEditor::updateValues() {
  if (audioProcessor.currentPatch < 8)
    mk80Page = 0;  // e.g. an MKS-20 patch chosen by MIDI or the host
  bool alternativeMode = tuneMode || chorusRateMode || chorusDepthMode ||
                         tremoloRateMode || tremoloDepthMode || mk80Page > 0;

  buttonMks20.enabled = !alternativeMode && audioProcessor.currentPatch < 8;
  buttonMk80.enabled = (!alternativeMode || mk80Page > 0) &&
                       audioProcessor.currentPatch >= 8;

  button1.enabled = !alternativeMode && audioProcessor.currentPatch % 8 == 0;
  button2.enabled = !alternativeMode && audioProcessor.currentPatch % 8 == 1;
  button3.enabled = !alternativeMode && audioProcessor.currentPatch % 8 == 2;
  button4.enabled = !alternativeMode && audioProcessor.currentPatch % 8 == 3;
  button5.enabled = !alternativeMode && audioProcessor.currentPatch % 8 == 4;
  button6.enabled = !alternativeMode && audioProcessor.currentPatch % 8 == 5;
  button7.enabled = !alternativeMode && audioProcessor.currentPatch % 8 == 6;
  button8.enabled = !alternativeMode && audioProcessor.currentPatch % 8 == 7;

  buttonTune.enabled = tuneMode;
  buttonChorusOnOff.enabled = *audioProcessor.chorusEnabled;
  buttonChorusParams.enabled = chorusRateMode || chorusDepthMode;
  buttonTremoloOnOff.enabled = *audioProcessor.tremoloEnabled;
  buttonTremoloParams.enabled = tremoloRateMode || tremoloDepthMode;
  buttonEfxOnOff.enabled = *audioProcessor.efxEnabled;
  buttonEfxParams.enabled = efxPhaserOnOffMode || efxPhaserRateMode ||
                            efxPhaserDepthMode || efxReverbOnOffMode ||
                            efxReverbTypeMode || efxReverbBalanceMode;

  if (tuneMode) {
    juce::String tuningString =
        "TUNING           " +
        juce::String(RdPiano_juceAudioProcessor::tuneHz(audioProcessor.masterTune), 1) +
        "Hz          ";
    lcd.setText(tuningString);
    alphaDial.setValue(audioProcessor.masterTune / 32767.0,
                       juce::dontSendNotification);
  } else if (chorusRateMode) {
    juce::String paramString =
        "CHORUS RATE    " +
        (*audioProcessor.chorusRate < 9 ? juce::String(" ")
                                        : juce::String("")) +
        juce::String(*audioProcessor.chorusRate + 1) + " _______________ ";
    paramString = paramString.replaceSection(
        17 + 1 + *audioProcessor.chorusRate, 1, "\xff");
    lcd.setText(paramString);
    alphaDial.setValue((*audioProcessor.chorusRate / 14.0) * 2.0 - 1.0,
                       juce::dontSendNotification);
  } else if (chorusDepthMode) {
    juce::String paramString =
        "CHORUS DEPTH   " +
        (*audioProcessor.chorusDepth < 9 ? juce::String(" ")
                                         : juce::String("")) +
        juce::String(*audioProcessor.chorusDepth + 1) + " _______________ ";
    paramString = paramString.replaceSection(
        17 + 1 + *audioProcessor.chorusDepth, 1, "\xff");
    lcd.setText(paramString);
    alphaDial.setValue((*audioProcessor.chorusDepth / 14.0) * 2.0 - 1.0,
                       juce::dontSendNotification);
  } else if (tremoloRateMode) {
    juce::String paramString =
        "TREMOLO RATE   " +
        (*audioProcessor.tremoloRate < 9 ? juce::String(" ")
                                         : juce::String("")) +
        juce::String(*audioProcessor.tremoloRate + 1) + " _______________ ";
    paramString = paramString.replaceSection(
        17 + 1 + *audioProcessor.tremoloRate, 1, "\xff");
    lcd.setText(paramString);
    alphaDial.setValue((*audioProcessor.tremoloRate / 14.0) * 2.0 - 1.0,
                       juce::dontSendNotification);
  } else if (tremoloDepthMode) {
    juce::String paramString =
        "TREMOLO DEPTH  " +
        (*audioProcessor.tremoloDepth < 9 ? juce::String(" ")
                                          : juce::String("")) +
        juce::String(*audioProcessor.tremoloDepth + 1) + " _______________ ";
    paramString = paramString.replaceSection(
        17 + 1 + *audioProcessor.tremoloDepth, 1, "\xff");
    lcd.setText(paramString);
    alphaDial.setValue((*audioProcessor.tremoloDepth / 14.0) * 2.0 - 1.0,
                       juce::dontSendNotification);
  } else if (efxPhaserRateMode) {
    int value = *audioProcessor.efxPhaserRate * 14;
    juce::String paramString =
        "PHASER RATE    " + (value < 9 ? juce::String(" ") : juce::String("")) +
        juce::String(value + 1) + " _______________ ";
    paramString = paramString.replaceSection(17 + 1 + value, 1, "\xff");
    lcd.setText(paramString);
    alphaDial.setValue((value / 14.0) * 2.0 - 1.0, juce::dontSendNotification);
  } else if (efxPhaserDepthMode) {
    int value = *audioProcessor.efxPhaserDepth * 14;
    juce::String paramString =
        "PHASER DEPTH   " + (value < 9 ? juce::String(" ") : juce::String("")) +
        juce::String(value + 1) + " _______________ ";
    paramString = paramString.replaceSection(17 + 1 + value, 1, "\xff");
    lcd.setText(paramString);
    alphaDial.setValue((value / 14.0) * 2.0 - 1.0, juce::dontSendNotification);
  } else if (mk80Page == 5) {
    const int value = audioProcessor.mk80Stretch->getIndex();
    lcd.setText(juce::String("STRETCH TUNING   ") +
                (value == 0 ? "OFF              " : value == 1 ? "1                " : "2                "));
    alphaDial.setValue(value - 1.0, juce::dontSendNotification);
  } else if (mk80Page > 0) {
    static const char *names[] = {"PUNCH", "TIGHTNESS", "BODY", "BRIGHTNESS"};
    const int value = *(juce::AudioParameterInt *)mk80PageParameter();
    juce::String line1 = juce::String(names[mk80Page - 1]);
    juce::String number(value);
    line1 = line1.paddedRight(' ', 17 - number.length()) + number;
    // 15-step bar like the other settings, for 0-32
    juce::String bar = " _______________ ";
    bar = bar.replaceSection(1 + (int)std::lround(value * 14 / 32.0), 1, "\xff");
    lcd.setText(line1 + bar);
    alphaDial.setValue(value / 16.0 - 1.0, juce::dontSendNotification);
  } else {
    lcd.setText(displayPatchNames[audioProcessor.currentPatch]);
    alphaDial.setValue(audioProcessor.currentPatch / 16.0 * 2.0 - 1,
                       juce::dontSendNotification);
  }

  volumeSlider.setValue(*audioProcessor.volume, juce::dontSendNotification);

  this->repaint();
}
