#include "MainComponent.h"
#include "audio/PatternMidi.h"
#include "StudioSPBrand.h"
#include <limits>
#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>

namespace studiosp::ui {
namespace {
const juce::Colour background(0xff111416), panel(0xff1c2225), muted(0xff8d9a9d), mint(0xffbcf468), orange(0xffff9260);
void text(juce::Graphics& g, const juce::String& value, juce::Rectangle<int> bounds, float size, juce::Colour colour, int alignment = juce::Justification::centredLeft) {
    g.setColour(colour); g.setFont(size); g.drawText(value, bounds, alignment);
}
juce::Image loadBrandLogo() {
    auto image = juce::ImageFileFormat::loadFrom(StudioSPBrand::StudioSPLogo_png, StudioSPBrand::StudioSPLogo_pngSize);
    if (!image.isValid()) return image;
    int left = image.getWidth(), top = image.getHeight(), right = -1, bottom = -1;
    {
        const juce::Image::BitmapData pixels(image, juce::Image::BitmapData::readOnly);
        for (int y = 0; y < image.getHeight(); ++y) for (int x = 0; x < image.getWidth(); ++x)
            if (pixels.getPixelColour(x, y).getAlpha() > 16) {
                left = std::min(left, x); top = std::min(top, y); right = std::max(right, x); bottom = std::max(bottom, y);
            }
    }
    // Fit the visible artwork, excluding the export's transparent canvas margins.
    return right >= left ? image.getClippedImage({left, top, right - left + 1, bottom - top + 1}) : image;
}
}
MainComponent::MainComponent(StudioSPProcessor& p) : AudioProcessorEditor(p), engine(p.engine), processor(p) {
    brandLogo = loadBrandLogo();
    look.setColour(juce::TextButton::buttonColourId, panel);
    look.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    stopButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff6b2f24));
    look.setColour(juce::ComboBox::backgroundColourId, panel);
    look.setColour(juce::Slider::rotarySliderFillColourId, mint);
    look.setColour(juce::Slider::thumbColourId, mint);
    look.setColour(juce::Slider::trackColourId, mint);
    setLookAndFeel(&look); setWantsKeyboardFocus(true);
    for (int i = 0; i < 16; ++i) { pads[i] = std::make_unique<PadComponent>(*this, i); addAndMakeVisible(*pads[i]); }
    for (auto* button : {&loadButton, &saveButton, &openButton, &resampleButton, &stopButton, &undoButton, &redoButton, &clearButton, &audioButton, &newProjectButton, &saveAsButton, &recentButton, &variationsButton, &rescueButton}) {
        addAndMakeVisible(button); button->setWantsKeyboardFocus(false);
    }
    loadButton.onClick = [this] { chooseSample(); }; saveButton.onClick = [this] { saveProject(false); };
    saveAsButton.onClick = [this] { saveProject(true); }; saveAsButton.setTooltip("Guardar el proyecto con otro nombre.");
    openButton.onClick = [this] { confirmUnsaved("abrir otro", [this] { chooseProject(); }); };
    recentButton.onClick = [this] { showRecentProjects(); };
    for (int bank = 0; bank < audio::AudioEngine::NUM_BANKS; ++bank) {
        auto& button = banks[bank]; addAndMakeVisible(button); button.setWantsKeyboardFocus(false);
        button.setButtonText("BANCO " + juce::String(bank + 1)); button.setTooltip("Tecla F" + juce::String(bank + 1) + ". MIDI "
            + juce::String(36 + bank * 16) + "-" + juce::String(51 + bank * 16));
        button.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff455c2b));
        button.onClick = [this, bank] { selectBank(bank); };
    }
    newProjectButton.onClick = [this] { requestNewProject(); };
    newProjectButton.setTooltip("Vaciar todos los bancos y restaurar ajustes para empezar otro proyecto.");
    addAndMakeVisible(creativePanel); creativePanel.setVisible(false);
    addAndMakeVisible(sequencerPanel); sequencerPanel.setVisible(false);
    sequencerPanel.onPad = [this](int pad, bool down) { if (down) press(pad); else release(pad); };
    sequencerPanel.onExportWav = [this](int pattern, int repeats, bool separate) { exportWav(pattern, repeats, separate); };
    sequencerPanel.onCancelExport = [this] { cancelExport = true; };
    sequencerPanel.onExport = [this](audio::PatternSequencer::State state, int pattern, double tempo) {
        exportPatternMidi(std::move(state), pattern, tempo);
    };
    addAndMakeVisible(sequencerButton); sequencerButton.setWantsKeyboardFocus(false);
    sequencerButton.onClick = [this] {
        closeCreativePanel(); sequencerPanel.setVisible(!sequencerPanel.isVisible());
        if (sequencerPanel.isVisible()) sequencerPanel.toFront(false);
    };
    variationsButton.onClick = [this] { openVariations(); };
    rescueButton.onClick = [this] { rescueImprovisation(); };
    variationsButton.setTooltip("Crear y comparar cuatro alternativas sin modificar el pad original.");
    rescueButton.setTooltip(es("Escuchar, recortar y guardar los últimos 30 segundos de StudioSP, con efectos."));
    creativePanel.onClose = [this] { closeCreativePanel(); };
    creativePanel.onStop = [this] { ++previewRequest; engine.stopPreview(); };
    creativePanel.onPreview = [this](model::PadData data) { ++previewRequest; engine.stopPreview(); engine.setPreview(std::move(data)); };
    creativePanel.onGenerate = [this](model::PadData data, audio::VariationOptions options) { generateVariations(std::move(data), options); };
    creativePanel.onSave = [this](model::PadData data, int destination, bool crop) { saveCreativeDraft(std::move(data), destination, crop); };
    addAndMakeVisible(interfaceSize); interfaceSize.setName("Interface scale");
    interfaceSize.setWantsKeyboardFocus(false);
    interfaceSize.setTooltip(es("Tamaño de la interfaz. Reduce el porcentaje si no cabe dentro del DAW."));
    for (int percent : {50, 60, 70, 80, 90, 100, 125, 150, 200})
        interfaceSize.addItem("UI " + juce::String(percent) + "%", percent);
    interfaceSize.onChange = [this] {
        const int percent = interfaceSize.getSelectedId();
        if (percent > 0) setSize(juce::roundToInt(designWidth * percent / 100.0),
                                 juce::roundToInt(designHeight * percent / 100.0));
    };
    resampleButton.onClick = [this] { toggleResample(); };
    stopButton.onClick = [this] { ++previewRequest; engine.stopPreview(); engine.panic(); if (engine.hasCapture()) engine.requestStopResampling(); armed = false; };
    undoButton.onClick = [this] { engine.history(false); refreshSelection(); };
    redoButton.onClick = [this] { engine.history(true); refreshSelection(); };
    clearButton.onClick = [this] { engine.replacePad(selected, {}); refreshSelection(); };
    audioButton.onClick = [] { if (auto* holder = juce::StandalonePluginHolder::getInstance()) holder->showAudioSettingsDialog(); };
    audioButton.setVisible(juce::JUCEApplicationBase::isStandaloneApp());
    addAndMakeVisible(sampleBrowser); sampleBrowser.onLoad = [this](const juce::File& file) { load(selected, file); };
    sampleBrowser.onError = [this](const juce::String& error) { status.setText(error, juce::dontSendNotification); };
    sampleBrowser.onStopPreview = [this] { ++previewRequest; engine.stopPreview(); };
    sampleBrowser.onPreview = [this](const juce::File& file) {
        const auto request = ++previewRequest; engine.stopPreview();
        status.setText("Preparando preescucha: " + file.getFileName(), juce::dontSendNotification);
        fileJobs.addJob([safe = juce::Component::SafePointer<MainComponent>(this), request, file] {
            model::PadData data; juce::String error;
            const bool loaded = audio::AudioEngine::readSampleFile(file, data, error);
            juce::MessageManager::callAsync([safe, request, file, error, loaded, data = std::move(data)]() mutable {
                if (!safe || safe->previewRequest != request) return;
                if (loaded) { safe->engine.setPreview(std::move(data)); safe->status.setText("Preescucha: " + file.getFileName(), juce::dontSendNotification); }
                else safe->status.setText(error, juce::dontSendNotification);
            });
        });
    };
    addAndMakeVisible(classicMode); classicMode.setWantsKeyboardFocus(false);
    addAndMakeVisible(stretch); stretch.setRange(0.5, 2, 0.01); stretch.setValue(1);
    stretch.setSliderStyle(juce::Slider::LinearHorizontal); stretch.setTextBoxStyle(juce::Slider::TextBoxRight, false, 90, 26);
    stretch.setTextValueSuffix(es(" x duración")); stretch.setTooltip(es("Duración respecto al original. Conserva pitch; APLICAR procesa en segundo plano."));
    addAndMakeVisible(stretchButton); stretchButton.setWantsKeyboardFocus(false);
    stretchButton.onClick = [this] {
        const int pad = selected; const double ratio = stretch.getValue(); const auto revision = engine.getRevisions()[pad];
        processingSample = true; refreshSelection();
        status.setText("Procesando stretch. El original se conserva; el siguiente disparo usara el resultado.", juce::dontSendNotification);
        fileJobs.addJob([this, safe = juce::Component::SafePointer<MainComponent>(this), pad, ratio, revision] {
            bool changed = false; juce::String message;
            try { changed = engine.setStretchRatio(pad, ratio, [this] { return cancelProcessing.load(); }, revision); }
            catch (const std::exception& error) { message = error.what(); }
            if (message.isEmpty()) message = changed ? "Stretch aplicado al " + padName(pad) + ". DESHACER disponible; ratio 1 restaura el original." : es("El pad cambió durante el procesamiento; resultado descartado.");
            juce::MessageManager::callAsync([safe, message] {
                if (!safe) return; safe->processingSample = false; safe->refreshSelection(); safe->status.setText(message, juce::dontSendNotification);
            });
        });
    };
    addAndMakeVisible(chopCount); chopCount.setWantsKeyboardFocus(false);
    chopCount.addItem("4 partes", 4); chopCount.addItem("8 partes", 8); chopCount.addItem("16 partes", 16); chopCount.setSelectedId(16);
    addAndMakeVisible(chopButton); chopButton.setWantsKeyboardFocus(false);
    chopButton.setTooltip("Divide IN/OUT en partes iguales. Reemplaza los pads 1-N del banco visible. DESHACER restaura todos los destinos.");
    chopCount.onChange = [this] { waveform.setChopPreview(chopCount.getSelectedId()); chopButton.setButtonText("CHOP -> PADS 1-" + juce::String(chopCount.getSelectedId())); refreshSelection(); };
    waveform.setChopPreview(16);
    chopButton.onClick = [this] {
        const int pad = selected, count = chopCount.getSelectedId(), first = bankStart(); const auto versions = engine.getRevisions();
        processingSample = true; refreshSelection();
        status.setText("Dividiendo IN/OUT hacia pads 1-" + juce::String(count) + " del banco " + juce::String(first / 16 + 1) + ".", juce::dontSendNotification);
        fileJobs.addJob([this, safe = juce::Component::SafePointer<MainComponent>(this), pad, count, first, versions] {
            const bool changed = !cancelProcessing.load() && engine.chopPad(pad, count, &versions, first);
            juce::MessageManager::callAsync([safe, changed, count] {
                if (!safe) return; safe->processingSample = false; safe->refreshSelection();
                safe->status.setText(changed ? "Chop listo en pads 1-" + juce::String(count) + ". DESHACER restaura todos los destinos." : es("Chop descartado: los pads cambiaron o la región es demasiado corta."), juce::dontSendNotification);
            });
        });
    };
    classicMode.setColour(juce::ToggleButton::textColourId, mint);
    classicMode.onClick = [this] {
        const int pad = selected; const bool enabled = classicMode.getToggleState();
        convertingClassic = true; classicMode.setEnabled(false);
        status.setText(enabled ? "Convirtiendo a 12 bits / 26.04 kHz en segundo plano..." : "Restaurando sonido original...", juce::dontSendNotification);
        fileJobs.addJob([this, safe = juce::Component::SafePointer<MainComponent>(this), pad, enabled] {
            bool changed = false;
            try { changed = engine.setClassicMode(pad, enabled, [this] { return cancelProcessing.load(); }); }
            catch (const std::exception&) { }
            juce::MessageManager::callAsync([safe, pad, enabled, changed] {
                if (!safe) return; safe->convertingClassic = false; safe->refreshSelection();
                safe->status.setText(changed ? "El " + padName(pad) + (enabled ? juce::String(" suena a 12 bits / 26.04 kHz. DESHACER disponible.") : es(" recuperó su sonido original.")) : es("El sample cambió durante la conversión. Vuelve a intentarlo."), juce::dontSendNotification);
            });
        });
    };
    addAndMakeVisible(inputRecordButton); inputRecordButton.setWantsKeyboardFocus(false);
    addAndMakeVisible(inputChannel); inputChannel.setWantsKeyboardFocus(false);
    inputChannel.addItem("INPUT 1 / MONO", 1); inputChannel.addItem("INPUT 2 / MONO", 2); inputChannel.addItem("INPUT 1 + 2 / STEREO", 3); inputChannel.setSelectedId(1);
    inputRecordButton.onClick = [this] {
        if (engine.hasCapture()) { engine.requestStopResampling(); return; }
        const int channel = inputChannel.getSelectedId() == 3 ? -1 : inputChannel.getSelectedId() - 1;
        int available = processor.getTotalNumInputChannels();
        if (auto* holder = juce::StandalonePluginHolder::getInstance()) {
            if (auto* device = holder->deviceManager.getCurrentAudioDevice()) available = device->getActiveInputChannels().countNumberOfSetBits();
            else available = 0;
            holder->getMuteInputValue().setValue(false);
        }
        if (available <= 0 || (channel >= 0 && channel >= available) || (channel < 0 && available < 2)) {
            status.setText("Activa los canales de entrada en AUDIO / MIDI (o en el DAW).", juce::dontSendNotification); return;
        }
        armed = false;
        status.setText(engine.startResampling(selected, true, channel) ? "Grabando entrada al " + padName(selected) + es(". STOP REC para terminar (máx. 60 s).") : "Espera a que termine la captura anterior.", juce::dontSendNotification);
    };
    for (auto* slider : {&cutoff, &drive, &delay, &master, &volume, &pitch, &pan, &trimStart, &trimEnd, &fadeIn, &fadeOut}) {
        addAndMakeVisible(slider); slider->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 88, 22); slider->setWantsKeyboardFocus(false);
        slider->setSliderStyle(slider == &trimStart || slider == &trimEnd || slider == &fadeIn || slider == &fadeOut ? juce::Slider::LinearHorizontal : juce::Slider::RotaryHorizontalVerticalDrag);
    }
    cutoff.setRange(40, 20000, 1); cutoff.setSkewFactorFromMidPoint(2000); cutoff.setTextValueSuffix(" Hz");
    master.setName("Master"); master.setRange(0, 150, 1); master.setTextValueSuffix(" %");
    master.setTooltip("Volumen general de StudioSP. No afecta a la preescucha.");
    drive.setRange(0, 1, 0.01); delay.setRange(0, 1, 0.01); volume.setRange(0, 2, 0.01);
    pitch.setRange(-24, 24, 0.01); pitch.setTextValueSuffix(" st"); pan.setRange(-1, 1, 0.01);
    trimStart.setRange(0, 100, 0.01); trimEnd.setRange(0, 100, 0.01); trimStart.setTextValueSuffix(" %"); trimEnd.setTextValueSuffix(" %");
    fadeIn.setRange(0, 100, 0.1); fadeOut.setRange(0, 100, 0.1); fadeIn.setTextValueSuffix(" ms"); fadeOut.setTextValueSuffix(" ms");
    cutoff.onValueChange = [this] { engine.cutoff = static_cast<float>(cutoff.getValue()); };
    drive.onValueChange = [this] { engine.drive = static_cast<float>(drive.getValue()); };
    delay.onValueChange = [this] { engine.delayMix = static_cast<float>(delay.getValue()); };
    master.onValueChange = [this] { engine.gain = static_cast<float>(master.getValue() / 100); };
    delayTime.setName("Delay time"); delayTime.addItem("375 ms", 1); delayTime.addItem("1/4", 2); delayTime.addItem("1/8", 3);
    delayTime.addItem("1/8 punt.", 4); delayTime.addItem("1/16", 5);
    delayTime.setTooltip("Tiempo del delay. Las divisiones siguen el BPM del secuenciador o del DAW.");
    delayTime.onChange = [this] { engine.delayDivision = delayTime.getSelectedId() - 1; };
    for (auto* slider : {&volume, &pitch, &pan, &trimStart, &trimEnd, &fadeIn, &fadeOut}) {
      slider->onDragStart = [this] { engine.rememberPadEdit(selected); editingControls = true; };
      slider->onDragEnd = [this] { editingControls = false; refreshSelection(); };
      slider->onValueChange = [this, slider] {
        if (updating) return;
        if (!editingControls) engine.rememberPadEdit(selected);
        engine.editPad(selected, [this, slider](auto& data) {
            if (slider == &volume) data.volume = static_cast<float>(volume.getValue());
            if (slider == &pitch) data.pitchSemitones = static_cast<float>(pitch.getValue());
            if (slider == &pan) data.pan = static_cast<float>(pan.getValue());
            if (slider == &fadeIn) data.fadeInMs = static_cast<float>(fadeIn.getValue());
            if (slider == &fadeOut) data.fadeOutMs = static_cast<float>(fadeOut.getValue());
            const int size = data.audioData.getNumSamples();
            if (slider == &trimStart || slider == &trimEnd) {
                const auto sample = static_cast<int64_t>(size * (slider == &trimStart ? trimStart.getValue() : trimEnd.getValue()) / 100);
                WaveformViewport::moveMarker(slider == &trimStart, sample, size, data.startSample, data.endSample);
                data.loopStartSample = data.startSample; data.loopEndSample = data.endSample;
            }
        });
        waveform.setPad(engine.getPad(selected));
        if (!editingControls) refreshSelection();
        repaint();
      };
    }
    mode.addItem("ONE SHOT", 1); mode.addItem("GATE", 2); mode.addItem("LOOP", 3);
    choke.addItem("Choke: no", 1); for (int i = 1; i <= 8; ++i) choke.addItem("Choke: " + juce::String(i), i + 1);
    for (auto* combo : {&mode, &choke, &delayTime}) { addAndMakeVisible(combo); combo->setWantsKeyboardFocus(false); }
    mode.onChange = [this] { engine.rememberPadEdit(selected); engine.editPad(selected, [this](auto& data) { data.mode = static_cast<model::PlaybackMode>(mode.getSelectedId() - 1); }); };
    choke.onChange = [this] { engine.rememberPadEdit(selected); engine.editPad(selected, [this](auto& data) { data.chokeGroup = choke.getSelectedId() - 1; }); };
    addAndMakeVisible(waveform);
    waveform.onBeginEdit = [this] { engine.rememberPadEdit(selected); };
    waveform.onTrim = [this](int64_t start, int64_t end) {
        engine.editPad(selected, [start, end](auto& data) { data.startSample = data.loopStartSample = start; data.endSample = data.loopEndSample = end; });
        refreshSelection();
    };
    addAndMakeVisible(status); status.setColour(juce::Label::textColourId, muted);
    status.setText("Carga audio o arrastra un archivo sobre un pad. MIDI: notas 36-99, 16 por banco.", juce::dontSendNotification);
    refreshSelection();
    setResizable(true, false);
    setResizeLimits(designWidth / 2, designHeight / 2, designWidth * 2, designHeight * 2);
    getConstrainer()->setFixedAspectRatio(static_cast<double>(designWidth) / designHeight);
    // Embedded editors share the screen with the DAW's browser, toolbars and wrapper.
    float initialScale = juce::JUCEApplicationBase::isStandaloneApp() ? 1.0f : 0.7f;
    if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
        initialScale = juce::jlimit(0.5f, initialScale, std::min(
            static_cast<float>(display->userArea.getWidth() - 80) / designWidth,
            static_cast<float>(display->userArea.getHeight() - 100) / designHeight));
    setSize(juce::roundToInt(designWidth * initialScale), juce::roundToInt(designHeight * initialScale));
    if (juce::JUCEApplicationBase::isStandaloneApp())
        autosave = std::make_unique<model::Autosave>(model::appDataFolder().getChildFile("autosave"));
    updateProjectState();
    startTimerHz(25);
}
MainComponent::~MainComponent() { stopTimer(); cancelProcessing = true; cancelExport = true; ++creativeGeneration; ++previewRequest; engine.stopPreview(); fileJobs.removeAllJobs(true, -1); rescueJobs.removeAllJobs(true, -1); exportJobs.removeAllJobs(true, -1); if (autosave) autosave->discard(); engine.panic(); setLookAndFeel(nullptr); }
void MainComponent::refreshSelection() {
    updating = true; const auto data = engine.getPad(selected);
    classicMode.setToggleState(data.classic12Bit, juce::dontSendNotification);
    classicMode.setEnabled(data.hasSample() && !convertingClassic && !processingSample);
    stretch.setValue(data.stretchRatio, juce::dontSendNotification);
    stretch.setEnabled(data.hasSample() && !processingSample && !convertingClassic);
    stretchButton.setEnabled(data.hasSample() && !processingSample && !convertingClassic);
    chopCount.setEnabled(!processingSample); chopButton.setEnabled(data.hasSample()
        && data.endSample - data.startSample >= chopCount.getSelectedId() && !processingSample && !convertingClassic);
    volume.setValue(data.volume, juce::dontSendNotification); pitch.setValue(data.pitchSemitones, juce::dontSendNotification); pan.setValue(data.pan, juce::dontSendNotification);
    const double size = std::max(1, data.audioData.getNumSamples());
    trimStart.setValue(100 * static_cast<double>(data.startSample) / size, juce::dontSendNotification);
    trimEnd.setValue(data.hasSample() ? 100 * static_cast<double>(data.endSample) / size : 100, juce::dontSendNotification);
    mode.setSelectedId(static_cast<int>(data.mode) + 1, juce::dontSendNotification); choke.setSelectedId(data.chokeGroup + 1, juce::dontSendNotification);
    fadeIn.setValue(data.fadeInMs, juce::dontSendNotification); fadeOut.setValue(data.fadeOutMs, juce::dontSendNotification); waveform.setPad(data);
    cutoff.setValue(engine.cutoff.load(), juce::dontSendNotification); drive.setValue(engine.drive.load(), juce::dontSendNotification); delay.setValue(engine.delayMix.load(), juce::dontSendNotification);
    master.setValue(engine.gain.load() * 100, juce::dontSendNotification); delayTime.setSelectedId(engine.delayDivision.load() + 1, juce::dontSendNotification);
    for (int bank = 0; bank < audio::AudioEngine::NUM_BANKS; ++bank) banks[bank].setToggleState(bank == selected / 16, juce::dontSendNotification);
    sequencerPanel.setBank(selected / 16); creativePanel.setPreferredBank(selected / 16);
    updating = false; repaint(); for (auto& pad : pads) pad->repaint();
}
void MainComponent::selectBank(int bank) { selected = bank * 16 + selected % 16; refreshSelection(); }
void MainComponent::press(int pad) {
    selected = pad; refreshSelection(); grabKeyboardFocus();
    if (armed) { armed = false; status.setText(engine.startResampling(pad) ? "Grabando al " + padName(pad) + es(". Toca otros pads; TERMINAR REC para acabar (máx. 60 s).") : "Espera a que termine el resample anterior.", juce::dontSendNotification); }
    else engine.enqueue(pad, true);
}
void MainComponent::release(int pad) { engine.enqueue(pad, false); }
void MainComponent::load(int pad, const juce::File& file) {
    status.setText("Cargando en segundo plano: " + file.getFileName(), juce::dontSendNotification);
    fileJobs.addJob([this, safe = juce::Component::SafePointer<MainComponent>(this), pad, file] {
        juce::String error; const bool success = engine.loadFile(pad, file, error);
        juce::MessageManager::callAsync([safe, pad, file, error, success] {
            if (!safe) return;
            if (success) { if (safe->selected == pad) safe->refreshSelection(); safe->status.setText("Sample cargado: " + file.getFileName(), juce::dontSendNotification); }
            else safe->status.setText(error, juce::dontSendNotification);
        });
    });
}
void MainComponent::toggleResample() {
    if (engine.hasCapture()) { engine.requestStopResampling(); status.setText("Finalizando captura...", juce::dontSendNotification); }
    else { armed = !armed; status.setText(armed ? "Selecciona el pad de destino para iniciar la captura." : "Resample cancelado.", juce::dontSendNotification); }
}
std::array<model::PadData, audio::AudioEngine::NUM_PADS> MainComponent::currentPads() const {
    const juce::ScopedLock guard(engine.mutex); return engine.pads;
}
void MainComponent::closeCreativePanel() {
    ++creativeGeneration; ++previewRequest; engine.stopPreview(); creativePanel.dismiss();
}
void MainComponent::openVariations() {
    const auto source = engine.getPad(selected);
    if (!source.hasSample()) { status.setText("Carga un sample en el pad seleccionado primero.", juce::dontSendNotification); return; }
    closeCreativePanel();
    sequencerPanel.setVisible(false);
    creativePanel.showVariations(source, selected, currentPads()); creativePanel.toFront(true);
}
void MainComponent::rescueImprovisation() {
    sequencerPanel.setVisible(false);
    closeCreativePanel(); const auto request = creativeGeneration.load();
    const auto position = engine.markRecentAudio();
    status.setText(es("Recuperando los últimos 30 segundos..."), juce::dontSendNotification);
    rescueJobs.addJob([this, safe = juce::Component::SafePointer<MainComponent>(this), request, position] {
        auto data = engine.rescueRecentAudio(position);
        juce::MessageManager::callAsync([safe, request, data = std::move(data)]() mutable {
            if (!safe || safe->creativeGeneration.load() != request) return;
            if (!data.hasSample()) { safe->status.setText("No se pudo rescatar audio. Toca unos pads y vuelve a pulsar RESCATAR.", juce::dontSendNotification); return; }
            safe->creativePanel.showRescue(std::move(data), safe->currentPads()); safe->creativePanel.toFront(true);
            safe->status.setText(es("Improvisación recuperada. Escucha, recorta y elige el destino."), juce::dontSendNotification);
        });
    });
}
void MainComponent::generateVariations(model::PadData data, audio::VariationOptions options) {
    const auto request = ++creativeGeneration;
    ++previewRequest; engine.stopPreview();
    const auto seed = juce::Random::getSystemRandom().nextInt64();
    creativePanel.setBusy(true); creativePanel.setMessage("Generando cuatro alternativas...");
    fileJobs.addJob([this, safe = juce::Component::SafePointer<MainComponent>(this), request, seed, options, data = std::move(data)] {
        std::array<model::PadData, 4> candidates; juce::String error;
        try { candidates = audio::makePadVariations(data, options, seed, [this, request] {
            return cancelProcessing.load() || creativeGeneration.load() != request;
        }); } catch (const std::exception& problem) { error = problem.what(); }
        juce::MessageManager::callAsync([safe, request, error, candidates = std::move(candidates)]() mutable {
            if (!safe || safe->creativeGeneration.load() != request) return;
            if (error.isNotEmpty()) { safe->creativePanel.setBusy(false); safe->creativePanel.setMessage(error); }
            else safe->creativePanel.setCandidates(std::move(candidates));
        });
    });
}
void MainComponent::saveCreativeDraft(model::PadData data, int destination, bool crop) {
    const auto request = creativeGeneration.load();
    uint64_t revision; bool occupied;
    { const juce::ScopedLock guard(engine.mutex);
      revision = engine.getRevisions()[destination]; occupied = engine.pads[destination].hasSample(); }
    creativePanel.setBusy(true);
    auto save = [safe = juce::Component::SafePointer<MainComponent>(this), request, revision, occupied, destination, crop, data = std::move(data)](int result) mutable {
        if (!safe || safe->creativeGeneration.load() != request) return;
        if (result != 1) { safe->creativePanel.setBusy(false); return; }
        safe->creativePanel.setMessage("Preparando audio para guardar...");
        auto* editor = safe.getComponent();
        editor->fileJobs.addJob([safe, request, revision, occupied, destination, crop, data = std::move(data)]() mutable {
            juce::String error;
            try { if (crop) data = audio::trimRescuedAudio(std::move(data)); }
            catch (const std::exception& problem) { error = problem.what(); }
            juce::MessageManager::callAsync([safe, request, revision, occupied, destination, error, data = std::move(data)]() mutable {
                if (!safe || safe->creativeGeneration.load() != request) return;
                if (error.isNotEmpty()) { safe->creativePanel.setBusy(false); safe->creativePanel.setMessage(error); return; }
                if (!safe->engine.commitDraft(destination, std::move(data), revision, occupied)) {
                    safe->creativePanel.setBusy(false); safe->creativePanel.setMessage(es("El destino cambió. Vuelve a elegir un pad y guarda otra vez.")); return;
                }
                safe->selected = destination; safe->closeCreativePanel(); safe->refreshSelection();
                safe->status.setText("Guardado en " + padName(destination) + ". DESHACER disponible.", juce::dontSendNotification);
            });
        });
    };
    if (occupied) juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::WarningIcon, "Reemplazar pad",
        "El " + padName(destination) + es(" contiene un sample. ¿Reemplazarlo? DESHACER permite recuperarlo."),
        "Reemplazar", "Cancelar", this, juce::ModalCallbackFunction::create(save));
    else save(1);
}
void MainComponent::confirmUnsaved(const juce::String& action, std::function<void()> proceed) {
    if (!processor.hasUnsavedChanges()) { proceed(); return; }
    newProjectButton.setEnabled(false); openButton.setEnabled(false); recentButton.setEnabled(false);
    juce::AlertWindow::showYesNoCancelBox(juce::MessageBoxIconType::QuestionIcon, "Cambios sin guardar",
        es("Hay cambios sin guardar en este proyecto. ¿Quieres guardarlos antes de ") + action + "?",
        "Guardar", "No guardar", "Cancelar", this,
        juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<MainComponent>(this), proceed = std::move(proceed)](int result) {
            if (!safe) return;
            safe->newProjectButton.setEnabled(true); safe->openButton.setEnabled(true); safe->recentButton.setEnabled(true);
            if (result == 1) safe->saveProject(false, proceed); // Continues only after a successful save.
            else if (result == 2) proceed();
        }));
}
void MainComponent::requestNewProject() { confirmUnsaved("empezar otro", [this] { startNewProject(); }); }
void MainComponent::startNewProject() {
    juce::Component::SafePointer<MainComponent> safe(this);
    safe->closeCreativePanel();
    safe->sequencerPanel.setVisible(false);
    ++safe->projectGeneration; ++safe->previewRequest; safe->chooser.reset();
    safe->resettingProject = true; safe->cancelProcessing = true;
    safe->engine.stopPreview(); safe->engine.cancelResampling(); safe->engine.panic();
    safe->armed = false; safe->padKeys.reset(); safe->setEnabled(false);
    safe->status.setText("Preparando proyecto nuevo...", juce::dontSendNotification);
    // Run after earlier file jobs so a late load/open cannot repopulate the new project.
    auto* editor = this;
    editor->fileJobs.addJob([editor, safe] {
        editor->engine.newProject(); const auto fingerprint = editor->engine.projectFingerprint();
        juce::MessageManager::callAsync([safe, fingerprint] {
            if (!safe) return;
            safe->processor.markSaved({}, fingerprint); safe->updateProjectState();
            safe->resettingProject = false; safe->cancelProcessing = false;
            safe->processingSample = safe->convertingClassic = safe->finishingCapture = false;
            safe->editingControls = false; safe->selected = 0;
            safe->inputChannel.setSelectedId(1, juce::dontSendNotification);
            safe->chopCount.setSelectedId(16, juce::dontSendNotification);
            safe->chopButton.setButtonText("CHOP -> PADS 1-16"); safe->waveform.setChopPreview(16);
            safe->setEnabled(true); safe->refreshSelection();
            safe->status.setText("Proyecto nuevo. Carga un sample para empezar.", juce::dontSendNotification);
            safe->grabKeyboardFocus();
        });
    });
}
void MainComponent::chooseSample() {
    chooser = std::make_unique<juce::FileChooser>("Cargar sample", juce::File{}, "*.wav;*.flac;*.aiff;*.aif");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<MainComponent>(this), destination = selected, generation = projectGeneration](const juce::FileChooser& dialog) {
            if (!safe || safe->projectGeneration != generation || dialog.getResult() == juce::File{}) return;
            safe->load(destination, dialog.getResult());
        });
}
void MainComponent::chooseProject() {
    chooser = std::make_unique<juce::FileChooser>("Abrir proyecto StudioSP", processor.getProjectFile(), "*.studiosp");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<MainComponent>(this), generation = projectGeneration](const juce::FileChooser& dialog) {
            if (safe && safe->projectGeneration == generation && dialog.getResult() != juce::File{}) safe->openProject(dialog.getResult());
        });
}
void MainComponent::openProject(const juce::File& file) {
    closeCreativePanel(); status.setText("Abriendo proyecto en segundo plano...", juce::dontSendNotification);
    fileJobs.addJob([this, safe = juce::Component::SafePointer<MainComponent>(this), file] {
        juce::MemoryBlock block; juce::String message; bool opened = false;
        if (!file.loadFileAsData(block) || block.getSize() > static_cast<size_t>(std::numeric_limits<int>::max())) message = "No se pudo abrir " + file.getFileName() + ".";
        else {
            opened = processor.restoreState(block.getData(), static_cast<int>(block.getSize()));
            message = opened ? "Proyecto abierto: " + file.getFileName() : es("Proyecto inválido o incompleto.");
        }
        const auto fingerprint = engine.projectFingerprint();
        juce::MessageManager::callAsync([safe, file, message, opened, fingerprint] {
            if (!safe) return;
            if (opened) { safe->processor.markSaved(file, fingerprint); model::addRecentProject(recentProjectsFile(), file); safe->updateProjectState(); safe->refreshSelection(); }
            safe->status.setText(message, juce::dontSendNotification);
        });
    });
}
void MainComponent::saveProject(bool chooseName, std::function<void()> then) {
    const auto current = processor.getProjectFile();
    if (!chooseName && current != juce::File{}) { writeProject(current, std::move(then)); return; }
    chooser = std::make_unique<juce::FileChooser>("Guardar proyecto StudioSP", current != juce::File{} ? current
        : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Mi beat.studiosp"), "*.studiosp");
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
        [safe = juce::Component::SafePointer<MainComponent>(this), generation = projectGeneration, then = std::move(then)](const juce::FileChooser& dialog) {
            if (!safe || safe->projectGeneration != generation || dialog.getResult() == juce::File{}) return;
            const auto chosen = dialog.getResult(), file = chosen.withFileExtension("studiosp");
            if (file != chosen && file.exists()) { // The dialog only warned about the name without extension.
                safe->status.setText("Ya existe " + file.getFileName() + es(". Elígelo en la lista para reemplazarlo o usa otro nombre."), juce::dontSendNotification); return;
            }
            safe->writeProject(file, then);
        });
}
void MainComponent::writeProject(const juce::File& file, std::function<void()> then) {
    status.setText("Guardando proyecto en segundo plano...", juce::dontSendNotification);
    fileJobs.addJob([this, safe = juce::Component::SafePointer<MainComponent>(this), file, then = std::move(then)] {
        // Taken first: an edit made while writing still counts as unsaved.
        const auto fingerprint = engine.projectFingerprint();
        juce::MemoryBlock block; processor.writeState(block, false);
        const bool saved = file.replaceWithData(block.getData(), block.getSize()); // Temporary file, then swap.
        juce::MessageManager::callAsync([safe, file, saved, fingerprint, then] {
            if (!safe) return;
            safe->status.setText(saved ? "Proyecto guardado: " + file.getFileName() : "No se pudo guardar " + file.getFileName() + ". El archivo anterior no se ha tocado.", juce::dontSendNotification);
            if (!saved) return;
            safe->processor.markSaved(file, fingerprint); model::addRecentProject(recentProjectsFile(), file); safe->updateProjectState();
            if (then) then();
        });
    });
}
void MainComponent::showRecentProjects() {
    const auto projects = model::readRecentProjects(recentProjectsFile()); juce::PopupMenu menu;
    if (projects.empty()) menu.addItem(-1, es("Todavía no hay proyectos recientes"), false);
    for (size_t i = 0; i < projects.size(); ++i)
        menu.addItem(static_cast<int>(i) + 1, projects[i].getFileNameWithoutExtension() + "   (" + projects[i].getParentDirectory().getFileName() + ")", projects[i].existsAsFile());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(recentButton), [safe = juce::Component::SafePointer<MainComponent>(this), projects](int chosen) {
        if (!safe || chosen < 1) return;
        const auto file = projects[static_cast<size_t>(chosen - 1)];
        safe->confirmUnsaved("abrir otro", [safe, file] { if (safe) safe->openProject(file); });
    });
}
void MainComponent::updateProjectState() {
    const auto file = processor.getProjectFile(); const bool unsaved = processor.hasUnsavedChanges();
    const auto label = (file == juce::File{} ? juce::String("nuevo") : file.getFileNameWithoutExtension()) + (unsaved ? " *" : "");
    if (label != projectLabel) { projectLabel = label; repaint(); }
    if (autosave) // The window does not exist yet the first time.
        if (auto* window = getTopLevelComponent(); window != nullptr && window != this && window->getName() != "StudioSP - " + label) window->setName("StudioSP - " + label);
    if (autosave && !unsaved && lastAutosave != 0) { lastAutosave = 0; fileJobs.addJob([this] { if (!processor.hasUnsavedChanges()) autosave->discard(); }); }
}
void MainComponent::runAutosave() {
    if (!autosave || !processor.hasUnsavedChanges()) return;
    const auto fingerprint = engine.projectFingerprint(); if (fingerprint == lastAutosave) return;
    lastAutosave = fingerprint;
    fileJobs.addJob([this, safe = juce::Component::SafePointer<MainComponent>(this)] {
        juce::MemoryBlock block; processor.writeState(block, true);
        if (!autosave->write(block)) juce::MessageManager::callAsync([safe] {
            if (safe) safe->status.setText("No se pudo autoguardar. Usa GUARDAR para no perder cambios.", juce::dontSendNotification);
        });
    });
}
void MainComponent::offerRecovery() {
    auto files = autosave->findAbandoned(); if (files.empty()) return;
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.getLastModificationTime() > b.getLastModificationTime(); });
    const auto file = files.front();
    // The first letter of each button is its shortcut: keep both away from the pad keys.
    juce::AlertWindow::showYesNoCancelBox(juce::MessageBoxIconType::QuestionIcon, "Recuperar proyecto",
        es("StudioSP se cerró de forma inesperada. Hay una copia automática del ") + file.getLastModificationTime().formatted("%d-%m-%Y a las %H:%M")
            + es(".\n\nUsarla reemplaza lo que está abierto ahora."), "Usar copia", "Borrar copia", es("Más tarde"), this,
        juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<MainComponent>(this), file](int result) {
            if (!safe || result == 0) return;
            if (result == 2) { file.deleteFile(); return; }
            auto* editor = safe.getComponent();
            editor->fileJobs.addJob([editor, safe, file] {
                juce::MemoryBlock block; juce::ValueTree root;
                const bool loaded = file.loadFileAsData(block) && editor->processor.restoreState(block.getData(), static_cast<int>(block.getSize()), &root);
                if (loaded && editor->autosave->write(block)) file.deleteFile(); // Protected again under this window.
                const juce::String path = root["sessionFile"].toString();
                juce::MessageManager::callAsync([safe, loaded, path] {
                    if (!safe) return;
                    if (loaded) { safe->processor.markUnsaved(juce::File::isAbsolutePath(path) ? juce::File(path) : juce::File{}); safe->lastAutosave = 1; safe->updateProjectState(); safe->refreshSelection(); }
                    safe->status.setText(loaded ? "Proyecto recuperado. Usa GUARDAR para conservarlo." : "No se pudo recuperar la copia; se conserva en su carpeta.", juce::dontSendNotification);
                });
            });
        }));
}
void MainComponent::exportWav(int pattern, int repeats, bool separatePads) {
    const auto source = std::make_shared<const audio::ExportSource>(audio::captureForExport(engine, pattern, repeats));
    const auto project = processor.getProjectFile();
    const auto name = (project == juce::File{} ? juce::String("StudioSP") : project.getFileNameWithoutExtension())
        + (pattern < 0 ? es(" - canción") : es(" - patrón ") + juce::String::charToString(static_cast<juce::juce_wchar>('A' + pattern)));
    const auto folder = project == juce::File{} ? juce::File::getSpecialLocation(juce::File::userMusicDirectory) : project.getParentDirectory();
    chooser = std::make_unique<juce::FileChooser>(separatePads ? "Nombre para la carpeta de pads" : "Exportar WAV", folder.getChildFile(name + ".wav"), "*.wav");
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
        | (separatePads ? 0 : juce::FileBrowserComponent::warnAboutOverwriting),
        [safe = juce::Component::SafePointer<MainComponent>(this), source, separatePads](const juce::FileChooser& dialog) {
            if (!safe || dialog.getResult() == juce::File{} || safe->exportPercent.load() >= 0) return;
            const auto chosen = dialog.getResult(); auto target = chosen.hasFileExtension("wav") ? chosen : chosen.getSiblingFile(chosen.getFileName() + ".wav");
            if (separatePads) target = target.getSiblingFile(target.getFileNameWithoutExtension() + " - pads").getNonexistentSibling();
            else if (target != chosen && target.exists()) {
                safe->status.setText("Ya existe " + target.getFileName() + es(". Elígelo en la lista para reemplazarlo o usa otro nombre."), juce::dontSendNotification); return;
            }
            auto* editor = safe.getComponent(); editor->cancelExport = false; editor->exportPercent = 0;
            editor->status.setText("Exportando " + target.getFileName() + "...", juce::dontSendNotification);
            editor->exportJobs.addJob([editor, safe, source, target, separatePads] {
                audio::ExportControl control; control.cancelled = [editor] { return editor->cancelExport.load(); };
                control.progress = [editor](double value) { editor->exportPercent = static_cast<int>(value * 100); };
                juce::String error;
                try { error = separatePads ? audio::exportStems(*source, target, control) : audio::exportMix(*source, target, control); }
                catch (const std::exception&) { error = "No hay memoria suficiente para exportar."; }
                editor->exportPercent = -1;
                juce::MessageManager::callAsync([safe, error, target] {
                    if (safe) safe->status.setText(error.isEmpty() ? "Exportado: " + target.getFullPathName() : error, juce::dontSendNotification);
                });
            });
        });
}
void MainComponent::exportPatternMidi(audio::PatternSequencer::State state, int pattern, double tempo) {
    const auto letter = juce::String::charToString(static_cast<juce::juce_wchar>('A' + pattern));
    chooser = std::make_unique<juce::FileChooser>(es("Exportar patrón MIDI ") + letter,
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("StudioSP-Pattern-" + letter + ".mid"), "*.mid");
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
        | juce::FileBrowserComponent::warnAboutOverwriting,
        [safe = juce::Component::SafePointer<MainComponent>(this), state = std::move(state), pattern, tempo](const juce::FileChooser& dialog) {
            if (!safe) return;
            auto file = dialog.getResult(); if (file == juce::File{}) return;
            if (!file.hasFileExtension("mid")) {
                safe->status.setText("Elige un nombre terminado en .mid para exportar MIDI.", juce::dontSendNotification); return;
            }
            safe->status.setText(es("Exportando patrón MIDI..."), juce::dontSendNotification);
            safe->fileJobs.addJob([safe, file, state, pattern, tempo] {
                juce::MemoryOutputStream bytes;
                const bool saved = audio::makePatternMidi(state, pattern, tempo).writeTo(bytes, 0)
                    && file.replaceWithData(bytes.getData(), bytes.getDataSize());
                juce::MessageManager::callAsync([safe, saved, file] {
                    if (safe) safe->status.setText(saved ? "MIDI exportado: " + file.getFileName() : "No se pudo exportar el archivo MIDI.", juce::dontSendNotification);
                });
            });
        });
}
bool MainComponent::keyPressed(const juce::KeyPress& key) {
    if (dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr) return false;
    if (key.getKeyCode() == juce::KeyPress::spaceKey) { stopButton.onClick(); return true; }
    if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'Z') { engine.history(key.getModifiers().isShiftDown()); refreshSelection(); return true; }
    if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'S') { saveProject(key.getModifiers().isShiftDown()); return true; }
    const int bankKeys[]{juce::KeyPress::F1Key, juce::KeyPress::F2Key, juce::KeyPress::F3Key, juce::KeyPress::F4Key};
    for (int bank = 0; bank < audio::AudioEngine::NUM_BANKS; ++bank) if (key.getKeyCode() == bankKeys[bank]) { selectBank(bank); return true; }
    return keyStateChanged(true);
}
bool MainComponent::keyStateChanged(bool) {
    if (dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr) return false;
    PadKeys::State down{};
    for (int i = 0; i < 16; ++i) down[i] = juce::KeyPress::isKeyCurrentlyDown(keys[i]);
    const auto modifiers = juce::ModifierKeys::getCurrentModifiers();
    const bool shortcut = modifiers.isCtrlDown() || modifiers.isAltDown() || modifiers.isCommandDown();
    return padKeys.update(down, shortcut, [this](int key) { keyPads[key] = bankStart() + key; press(keyPads[key]); },
        [this](int key) { release(keyPads[key]); }); // The bank may have changed while the key was down.
}
void MainComponent::focusLost(FocusChangeType) { padKeys.releaseAll([this](int key) { release(keyPads[key]); }); }
void MainComponent::timerCallback() {
    if (resettingProject) return;
    if (!inputEnabled) if (auto* holder = juce::StandalonePluginHolder::getInstance()) {
        holder->getMuteInputValue().setValue(false); inputEnabled = true;
    }
    engine.collectRetired(); engine.finishTake(); sequencerPanel.setExportProgress(exportPercent.load());
    ++ticks;
    if (ticks % 25 == 0) updateProjectState();
    if (autosave && ticks == 25) offerRecovery();
    if (ticks % (25 * 120) == 0) runAutosave();
    const auto sounding = engine.activePads.load();
    for (int bank = 0; bank < audio::AudioEngine::NUM_BANKS; ++bank)
        banks[bank].setColour(juce::TextButton::textColourOffId, (sounding >> (bank * 16)) & 0xffffu ? mint : juce::Colours::white);
    if (engine.isCaptureStopping()) processor.acknowledgeCaptureStop();
    if (engine.hasCapture() && engine.isCaptureReady() && !finishingCapture) {
        finishingCapture = true;
        fileJobs.addJob([this, safe = juce::Component::SafePointer<MainComponent>(this)] {
            int destination = -1;
            const bool saved = engine.finishResampling(&destination);
            juce::MessageManager::callAsync([safe, saved, destination] {
                if (!safe) return; safe->finishingCapture = false;
                if (saved) safe->selected = destination;
                safe->refreshSelection();
                safe->status.setText(saved ? "Captura guardada en el " + padName(destination) + ". Usa GUARDAR para conservarla en el proyecto. DESHACER disponible." : es("Captura vacía o cancelada."), juce::dontSendNotification);
            });
        });
    }
    resampleButton.setButtonText(engine.isCaptureStopping() || finishingCapture ? "FINALIZANDO" : engine.recording.load() ? "TERMINAR REC" : armed ? "ELIGE UN PAD" : "RESAMPLE");
    inputRecordButton.setButtonText(engine.isCaptureStopping() || finishingCapture ? "FINALIZANDO" : engine.hasCapture() && engine.isInputCapture() ? "STOP REC" : "REC INPUT");
    inputRecordButton.setEnabled(!engine.hasCapture() || engine.isInputCapture());
    inputChannel.setEnabled(!engine.hasCapture());
    repaint(); for (auto& pad : pads) pad->repaint();
}
void MainComponent::resized() {
    sequencerButton.setBounds(790, 88, 135, 32);
    sequencerPanel.setBounds(32, 174, 1048, 700);
    stretch.setBounds(386, 124, 216, 32); stretchButton.setBounds(610, 124, 144, 32);
    chopCount.setBounds(512, 88, 90, 32); chopButton.setBounds(610, 88, 144, 32);
    classicMode.setBounds(846, 182, 220, 26);
    sampleBrowser.setBounds(1100, 28, 340, 846);
    inputChannel.setBounds(32, 766, 270, 32); inputRecordButton.setBounds(318, 766, 170, 32);
    newProjectButton.setBounds(44, 88, 62, 32); saveAsButton.setBounds(270, 88, 80, 32); recentButton.setBounds(44, 124, 100, 32);
    for (int bank = 0; bank < audio::AudioEngine::NUM_BANKS; ++bank) banks[bank].setBounds(338 + bank * 70, 24, 64, 32);
    variationsButton.setBounds(790, 124, 135, 32); rescueButton.setBounds(933, 124, 135, 32);
    creativePanel.setBounds(32, 174, 1048, 700);
    interfaceSize.setBounds(962, 24, 118, 32);
    openButton.setBounds(114, 88, 62, 32); saveButton.setBounds(184, 88, 78, 32); audioButton.setBounds(622, 24, 160, 32);
    loadButton.setBounds(386, 88, 118, 32); resampleButton.setBounds(933, 88, 135, 32); stopButton.setBounds(790, 24, 164, 32);
    undoButton.setBounds(152, 124, 99, 32); redoButton.setBounds(259, 124, 91, 32);
    for (int i = 0; i < 16; ++i) { const int row = 3 - i / 4, col = i % 4; pads[i]->setBounds(32 + col * 141, 190 + row * 128, 129, 116); }
    cutoff.setBounds(636, 550, 104, 104); drive.setBounds(745, 550, 104, 104); delay.setBounds(854, 550, 104, 104); master.setBounds(963, 550, 104, 104);
    delayTime.setBounds(936, 506, 130, 26);
    mode.setBounds(636, 666, 138, 32); choke.setBounds(786, 666, 138, 32); clearButton.setBounds(936, 666, 130, 32);
    volume.setBounds(636, 730, 135, 106); pitch.setBounds(786, 730, 135, 106); pan.setBounds(936, 730, 135, 106);
    waveform.setBounds(636, 254, 430, 128);
    trimStart.setBounds(636, 385, 205, 50); trimEnd.setBounds(861, 385, 205, 50);
    fadeIn.setBounds(636, 451, 205, 45); fadeOut.setBounds(861, 451, 205, 45);
    status.setBounds(32, 886, 1036, 26);
    interfaceScale = std::min(static_cast<float>(getWidth()) / designWidth,
                              static_cast<float>(getHeight()) / designHeight);
    const int percent = juce::roundToInt(interfaceScale * 100);
    interfaceSize.setSelectedId(0, juce::dontSendNotification);
    interfaceSize.setText("UI " + juce::String(percent) + "%", juce::dontSendNotification);
    for (auto* child : getChildren()) child->setTransform(juce::AffineTransform::scale(interfaceScale));
}
void MainComponent::paint(juce::Graphics& g) {
    g.fillAll(background);
    g.addTransform(juce::AffineTransform::scale(interfaceScale));
    g.drawImage(brandLogo, juce::Rectangle<float>{32, 16, 280, 45}, juce::RectanglePlacement::centred);
    const auto group = [&g](const juce::String& title, juce::Rectangle<int> area) {
        g.setColour(panel); g.fillRoundedRectangle(area.toFloat(), 8);
        text(g, title, area.withTrimmedLeft(12).withHeight(20), 11, mint);
    };
    group("PROYECTO / " + projectLabel, {32, 67, 330, 97}); group("SAMPLE", {374, 67, 392, 97}); group("CREAR", {778, 67, 302, 97});
    g.setColour(panel); g.fillRoundedRectangle(620, 174, 460, 326, 10);
    text(g, "BANCO " + juce::String(selected / 16 + 1) + " / PAD " + juce::String(selected % 16 + 1).paddedLeft('0', 2), {636, 184, 205, 24}, 12, mint);
    { const juce::ScopedLock guard(engine.mutex); const auto& pad = engine.pads[selected];
      text(g, juce::String(pad.sampleName), {636, 209, 350, 28}, 19, juce::Colours::white);
      text(g, (pad.classic12Bit ? "12-bit / 26.04 kHz / " : juce::String(pad.sampleRate / 1000, 1) + " kHz / ") + juce::String(pad.audioData.getNumSamples() / pad.sampleRate * pad.stretchRatio, 2) + " s / ONDA ORIGINAL", {636, 238, 430, 22}, 12, muted); }
    text(g, "FADE IN", {636, 435, 205, 16}, 10, muted);
    text(g, "FADE OUT", {861, 435, 205, 16}, 10, muted);
    text(g, "EFECTOS / MASTER", {636, 508, 196, 24}, 12, mint);
    text(g, "CUTOFF", {636, 534, 104, 20}, 11, muted, juce::Justification::centred);
    text(g, "DRIVE", {745, 534, 104, 20}, 11, muted, juce::Justification::centred);
    text(g, "DELAY", {854, 534, 104, 20}, 11, muted, juce::Justification::centred);
    text(g, "MASTER", {963, 534, 104, 20}, 11, muted, juce::Justification::centred);
    text(g, "TIEMPO DELAY", {836, 508, 94, 24}, 10, muted, juce::Justification::centredRight);
    text(g, "NIVEL", {636, 712, 135, 20}, 11, muted, juce::Justification::centred);
    text(g, "PITCH", {786, 712, 135, 20}, 11, muted, juce::Justification::centred);
    text(g, "PAN", {936, 712, 135, 20}, 11, muted, juce::Justification::centred);
    text(g, "ESPACIO: STOP     /     ARRASTRA AUDIO A UN PAD", {32, 711, 580, 24}, 11, muted);
    text(g, "ONDA: RUEDA PARA ZOOM / SHIFT + RUEDA PARA DESPLAZAR", {32, 746, 570, 24}, 11, muted);
    text(g, "NIVEL DE ENTRADA / GRABA SIN EFECTOS EN EL PAD ELEGIDO", {32, 808, 570, 24}, 11, muted);
    g.setColour(panel); g.fillRoundedRectangle(32, 842, 556, 7, 3);
    g.setColour(engine.inputPeak.load() >= 1 ? orange : mint); g.fillRoundedRectangle(32, 842, 556 * juce::jlimit(0.0f, 1.0f, engine.inputPeak.load()), 7, 3);
    g.setColour(panel); g.fillRoundedRectangle(636, 846, 430, 7, 3);
    g.setColour(engine.recording.load() ? orange : mint); g.fillRoundedRectangle(636, 846, 430 * engine.peak.load(), 7, 3);
    if (engine.recording.load()) text(g, "REC " + juce::String(engine.recordedSamples.load() / engine.getSampleRate(), 1) + " s", {636, 860, 430, 22}, 12, orange);
}

void PadComponent::paint(juce::Graphics& g) {
    const bool active = (editor.engine.activePads.load() & (uint64_t{1} << global())) != 0, selected = editor.selected == global();
    const auto bounds = getLocalBounds().toFloat().reduced(1);
    g.setColour(active ? mint.withAlpha(0.25f) : panel); g.fillRoundedRectangle(bounds, 9);
    g.setColour(hovering || selected || active ? mint : juce::Colour(0xff323b3e)); g.drawRoundedRectangle(bounds, 9, selected ? 2.0f : 1.0f);
    text(g, juce::String(pad + 1).paddedLeft('0', 2), {12, 8, 64, 28}, 21, active ? mint : juce::Colours::white);
    text(g, juce::String::charToString(MainComponent::keys[pad]), {86, 12, 28, 22}, 12, muted, juce::Justification::centred);
    const juce::ScopedLock guard(editor.engine.mutex); const auto& data = editor.engine.pads[global()];
    text(g, data.hasSample() ? juce::String(data.sampleName) : es("Vacío"), {12, 66, 104, 28}, 12, data.hasSample() ? juce::Colours::white : muted);
    g.setColour(data.hasSample() ? mint : muted.withAlpha(0.3f)); g.fillRoundedRectangle(12, 100, data.hasSample() ? 104.0f : 22.0f, 3, 1);
}
void PadComponent::mouseDown(const juce::MouseEvent& event) { if (event.mods.isRightButtonDown()) return; pressed = global(); editor.press(pressed); }
int PadComponent::global() const { return editor.bankStart() + pad; }
void PadComponent::mouseUp(const juce::MouseEvent&) { if (pressed >= 0) editor.release(pressed); pressed = -1; }
bool PadComponent::isInterestedInFileDrag(const juce::StringArray& files) { return files.size() == 1 && juce::File(files[0]).hasFileExtension("wav;flac;aiff;aif"); }
void PadComponent::filesDropped(const juce::StringArray& files, int, int) { hovering = false; if (files.size() == 1) editor.load(global(), juce::File(files[0])); repaint(); }
}
