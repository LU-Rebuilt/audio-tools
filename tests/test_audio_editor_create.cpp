// Tests of creating, moving and deleting objects of FMOD projects in the LU Audio Editor.

#include "fmod_changes.h"
#include "fmod_dialogs.h"
#include "fmod_edit_fixtures.h"
#include "fmod_objects.h"
#include "sound_encoder.h"

#include "fmod/fev/fev_edit.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QTimer>
#include <QUndoStack>

#include <set>

using namespace audio_editor;
using namespace fmod_samples;
using namespace fmod_fixtures;

namespace {

class Create : public Steps {
protected:
    const FevEvent& find(const char* path) {
        for (size_t i = 0; i < doc->eventCount(); ++i)
            if (doc->eventPath(int(i)) == path) return doc->event(int(i));
        throw std::runtime_error(std::string("no event ") + path);
    }
    // The definition that a sound of an event plays.
    std::string plays(const char* path, size_t layer = 0, size_t sound = 0) {
        return doc->fev().sound_definitions.at(find(path).layers.at(layer).sound_instances.at(sound).sound_definition_index).name;
    }
    void setUpGroups() {
        createGroup(*doc, 0, "Second");  // groups are now 0 Root, 1 Effects, 2 Second
        doc->undoStack().clear();
    }
};

} // namespace

TEST_F(Create, Groups) {
    EXPECT_EQ(step([&] { createGroup(*doc, 0, "Second"); }), QStringList{"+event group Root / event group Second"});
    EXPECT_EQ(doc->groupPath(doc->shown().index), "Root/Second");
    step([&] { createGroup(*doc, -1, "Top"); });
    EXPECT_EQ(doc->groupPath(3), "Top");
    step([&] { moveGroup(*doc, 1, 3); });  // Effects
    EXPECT_EQ(doc->groupPath(doc->shown().index), "Top/Effects");
    EXPECT_EQ(find("Top/Effects/Hum").layers.size(), 1u);
    step([&] { duplicateGroup(*doc, doc->shown().index); });
    EXPECT_EQ(doc->groupPath(doc->shown().index), "Top/Effects 2");
    EXPECT_NE(std::memcmp(find("Top/Effects/Hum").guid, find("Top/Effects 2/Hum").guid, 16), 0);
    EXPECT_EQ(plays("Top/Effects 2/Hum"), "/Tone");
    step([&] { renameGroup(*doc, doc->shown().index, "Other"); });
    EXPECT_EQ(find("Top/Other/Bang").name, "Bang");
    step([&] { moveBy(*doc, doc->shown(), {}, -1, -1); });
    EXPECT_EQ(doc->groupPath(doc->shown().index), "Top/Other");
    EXPECT_EQ(doc->fev().event_groups[1].subgroups[0].name, "Other");
    step([&] { deleteGroup(*doc, doc->shown().index); });
    EXPECT_EQ(doc->eventCount(), 2u);
    fails([&] { moveGroup(*doc, 2, 3); });  // Top into Effects
    fails([&] { createGroup(*doc, -1, "root"); });
    while (doc->undoStack().canUndo()) doc->undoStack().undo();
    EXPECT_EQ(doc->bytes(), original);
}

TEST_F(Create, Events) {
    setUpGroups();
    EXPECT_EQ(step([&] { createEvent(*doc, 2, "One", 1); }), QStringList{"+event group Root / event group Second / event One"});
    const FevEvent one = find("Root/Second/One");
    EXPECT_EQ(one.event_type, FevEventType::SIMPLE);
    EXPECT_EQ(one.category, "SFX");  // what the others have, not master
    EXPECT_EQ(one.guid[7] >> 4, 4);  // random
    EXPECT_EQ(one.guid[8] >> 6, 2);
    EXPECT_EQ(plays("Root/Second/One"), "/a/Both");
    step([&] { createEvent(*doc, 2, "Many", -1); });
    EXPECT_EQ(find("Root/Second/Many").event_type, FevEventType::COMPLEX);
    EXPECT_EQ(find("Root/Second/Many").layers.size(), 1u);
    // Bang 0, Hum 1, One 2, Many 3
    step([&] { duplicateEvent(*doc, 1); });
    EXPECT_EQ(doc->eventPath(doc->shown().index), "Root/Effects/Hum 2");
    EXPECT_EQ(plays("Root/Effects/Hum 2"), "/Tone");
    EXPECT_EQ(step([&] { renameEvent(*doc, 2, "Buzz"); }).filter("event Buzz").size(), 1);
    step([&] { moveEvents(*doc, {0, 2}, 2); });
    EXPECT_EQ(doc->eventPath(1), "Root/Second/One");
    EXPECT_EQ(doc->eventPath(3), "Root/Second/Bang");
    EXPECT_EQ(doc->eventPath(4), "Root/Second/Buzz");
    step([&] { moveBy(*doc, {FmodPlace::Event, 4}, {}, -1, -1); });
    EXPECT_EQ(doc->eventPath(3), "Root/Second/Buzz");
    EXPECT_FALSE(canMoveBy(*doc, {FmodPlace::Event, 1}, {}, -1, -1));
    step([&] { deleteEvents(*doc, {0, 3}); });
    EXPECT_EQ(doc->eventCount(), 3u);
    EXPECT_EQ(fails([&] { createEvent(*doc, 2, "one", 0); }), "There is already an event with the name one here.");
    fails([&] { createEvent(*doc, 2, "a/b", 0); });
    fails([&] { createEvent(*doc, 2, "", 0); });
    fails([&] { renameEvent(*doc, 0, "Bang"); });
}

TEST_F(Create, EventsAreOtherwiseLikeTheOthers) {
    // Deleting an event and making the same one again gives the same file, but for the GUID.
    const FevEvent bang = ev(0);
    deleteEvents(*doc, {0});
    createEvent(*doc, 1, "Bang", 0);
    moveBy(*doc, doc->shown(), {}, -1, -1);
    FevFile f = doc->fev();
    auto& made = f.event_groups[0].subgroups[0].events[0];
    EXPECT_EQ(made.name, "Bang");
    EXPECT_NE(std::memcmp(made.guid, bang.guid, 16), 0);
    std::memcpy(made.guid, bang.guid, 16);
    made.category = bang.category;
    // The test project's events have a few settings that are not Designer's.
    for (const auto& d : differences(reopened(original), f)) EXPECT_TRUE(d.startsWith("event group Root / event group Effects / event Bang: ")) << d.toStdString();
}

TEST_F(Create, LayersAndSounds) {
    step([&] { createLayer(*doc, 1); });
    EXPECT_EQ(ev(1).layers[1].control_parameter_index, 0);
    step([&] { createSound(*doc, 1, 1, 0); });
    step([&] { createSound(*doc, 1, 1, 1); });
    EXPECT_EQ(plays("Root/Effects/Hum", 1, 1), "/a/Both");
    step([&] { duplicateSound(*doc, 1, 1, 0); });
    step([&] { moveBy(*doc, {FmodPlace::Event, 1, 1, 2}, "sound", -1, -1); });
    EXPECT_EQ(plays("Root/Effects/Hum", 1, 1), "/a/Both");
    step([&] { moveSound(*doc, 1, 1, 1, 0); });
    EXPECT_EQ(plays("Root/Effects/Hum", 0, 1), "/a/Both");
    step([&] { setSoundDefinition(*doc, 1, 0, 1, 2); });
    step([&] { deleteSound(*doc, 1, 1, 0); });
    EXPECT_EQ(ev(1).layers[1].sound_instances.size(), 1u);
    step([&] { duplicateLayer(*doc, 1, 0); });
    EXPECT_EQ(ev(1).layers.size(), 3u);
    EXPECT_EQ(ev(1).parameters[0].envelope_count, 4u);
    step([&] { moveBy(*doc, {FmodPlace::Event, 1, 2}, "layer", -1, -1); });
    EXPECT_EQ(ev(1).layers[1].sound_instances.size(), 1u);
    step([&] { setLayerParameter(*doc, 1, 1, -1); });
    step([&] { deleteLayer(*doc, 1, 0); });
    EXPECT_EQ(ev(1).parameters[0].envelope_count, 2u);
    fails([&] { deleteLayer(*doc, 0, 0); });
    while (doc->undoStack().canUndo()) doc->undoStack().undo();
    EXPECT_EQ(doc->bytes(), original);
}

TEST_F(Create, SimpleEventsGrow) {
    ASSERT_EQ(ev(0).event_type, FevEventType::SIMPLE);
    step([&] { createLayer(*doc, 0); });
    EXPECT_EQ(ev(0).event_type, FevEventType::COMPLEX);
    EXPECT_EQ(ev(0).layers[0].layer_flags[0], 2);
    step([&] { deleteLayer(*doc, 0, 1); });
    EXPECT_EQ(ev(0).event_type, FevEventType::SIMPLE);
    EXPECT_EQ(doc->bytes(), original);
}

TEST_F(Create, OverlappingSoundsFade) {
    createSound(*doc, 1, 0, 0);
    ASSERT_EQ(doc->set({{FmodPlace::Event, 1, 0, 0}}, setting("sound", "length"), 0.5), "");
    ASSERT_EQ(doc->set({{FmodPlace::Event, 1, 0, 1}}, setting("sound", "length"), 0.5), "");
    ASSERT_EQ(doc->set({{FmodPlace::Event, 1, 0, 1}}, setting("sound", "start"), 0.25), "");
    EXPECT_FLOAT_EQ(ev(1).layers[0].sound_instances[0].fade_out_length, 0.5f);
    EXPECT_FLOAT_EQ(ev(1).layers[0].sound_instances[1].fade_in_length, 0.5f);
    EXPECT_FLOAT_EQ(ev(1).layers[0].sound_instances[0].fade_in_length, -1.0f);
}

TEST_F(Create, Parameters) {
    step([&] { createParameter(*doc, 1, "speed"); });
    EXPECT_EQ(ev(1).parameters[1].maximum_value, 1);
    EXPECT_EQ(fev_primary(ev(1)), 0);
    step([&] { setEffectParameter(*doc, 1, 0, 0, 1); });
    EXPECT_EQ(ev(1).parameters[1].envelope_count, 1u);
    step([&] { makePrimary(*doc, 1, 1); });
    EXPECT_EQ(fev_primary(ev(1)), 1);
    step([&] { renameParameter(*doc, 1, 1, "rate"); });
    step([&] { moveBy(*doc, {FmodPlace::Event, 1, 1}, "parameter", -1, -1); });
    EXPECT_EQ(ev(1).parameters[0].name, "rate");
    EXPECT_EQ(ev(1).layers[0].control_parameter_index, 1);
    EXPECT_EQ(ev(1).layers[0].effect_envelopes[0].control_parameter_index, 0);
    step([&] { deleteParameter(*doc, 1, 0); });
    EXPECT_EQ(ev(1).layers[0].effect_envelopes.size(), 1u);  // its curve went too
    EXPECT_EQ(ev(1).layers[0].control_parameter_index, 0);
    fails([&] { createParameter(*doc, 1, "(distance)"); });
}

TEST_F(Create, Effects) {
    const auto& types = fev_effect_types();
    const auto type = [&](const char* name) {
        for (size_t t = 0; t < types.size(); ++t)
            if (std::string(types[t].name) == name) return int(t);
        throw std::runtime_error(name);
    };
    EXPECT_EQ(fails([&] { createEffect(*doc, 1, 0, type("Pan"), 0); }), "Pan is for events in 2D, and this one is in 3D.");
    for (size_t t = 1; t < types.size(); ++t) {
        if (types[t].only == 2) continue;
        if (std::string(types[t].name) == "FMOD Lowpass Simple") {
            fails([&] { createEffect(*doc, 1, 0, int(t), 0); });  // is there
            continue;
        }
        const size_t before = ev(1).layers[0].effect_envelopes.size();
        step([&] { createEffect(*doc, 1, 0, int(t), 0); });
        EXPECT_EQ(ev(1).layers[0].effect_envelopes.size(), before + types[t].curves.size());
        for (size_t v = before; v < ev(1).layers[0].effect_envelopes.size(); ++v) EXPECT_EQ(fixedCurve(*doc, 1, 0, int(v)), "");
        EXPECT_EQ(said(projectChanges(doc->savedProject(), doc->fev())), QStringList{QString("created effect Root/Effects/Hum / layer 1 / effect ") + types[t].name});
        doc->undoStack().undo();
    }
    for (const char* name : {"Pitch", "3D Pan Level", "Occlusion", "FMOD Highpass"}) createEffect(*doc, 1, 0, type(name), 0);
    // Volume, Lowpass, Pitch, Pan Level, Occlusion (2), Highpass (2)
    step([&] { setCurve(*doc, 1, 0, 2, {{0, 0.5f, FevCurveShape::LINEAR}, {0.25f, 0.75f, FevCurveShape::LOG}, {1, 0, FevCurveShape::FLAT_ENDED}}); });
    EXPECT_EQ(ev(1).layers[0].effect_envelopes[2].points.size(), 3u);
    step([&] { setEffectMuted(*doc, 1, 0, 5, true); });
    EXPECT_TRUE(ev(1).layers[0].effect_envelopes[4].envelope_flags & 1);
    step([&] { moveBy(*doc, {FmodPlace::Event, 1, 0}, "effect", 5, -1); });
    EXPECT_EQ(ev(1).layers[0].effect_envelopes[3].envelope_flags, 0x2005u);
    EXPECT_EQ(ev(1).layers[0].effect_envelopes[4].parent_envelope_index, 3);
    step([&] { moveBy(*doc, {FmodPlace::Event, 1, 0}, "effect", 4, 1); });
    step([&] { deleteEffect(*doc, 1, 0, 5); });
    EXPECT_EQ(ev(1).layers[0].effect_envelopes.size(), 6u);
    EXPECT_EQ(ev(1).parameters[0].envelope_count, 6u);
    // Frequencies go by octaves or evenly.
    EXPECT_EQ(ev(1).layers[0].effect_envelopes[4].enabled, 1);
    doc->undoStack().clear();
    const FevFile was = doc->fev();
    step([&] { setCurveScale(*doc, 1, 0, 4, false); });
    EXPECT_EQ(said(projectChanges(was, doc->fev())), QStringList{"Root/Effects/Hum / layer 1 / effect FMOD Highpass: Cutoff frequency: scale by octaves > even"});
    fails([&] { setCurveScale(*doc, 1, 0, 5, true); });  // the resonance
    fails([&] { setCurve(*doc, 1, 0, 0, {}); });
    fails([&] { setCurve(*doc, 1, 0, 0, {{0.5f, 1}}); });
    fails([&] { setCurve(*doc, 1, 0, 0, {{0, 1}, {0.5f, 2}}); });
    fails([&] { setCurve(*doc, 1, 0, 0, {{0, 1}, {0.5f, 1}, {0.4f, 1}}); });
}

TEST_F(Create, CurvesThatFmodDoesNotHaveStay) {
    FevFile f = project();
    auto& strange = f.event_groups[0].subgroups[0].events[1].layers[0].effect_envelopes[0];
    strange.envelope_flags = 4;
    strange.name = "A plugin of its own";
    load(f);
    EXPECT_FALSE(fixedCurve(*doc, 1, 0, 0).isEmpty());
    EXPECT_TRUE(fixedCurve(*doc, 1, 0, 1).isEmpty());
    fails([&] { setCurve(*doc, 1, 0, 0, {{0, 1}}); });
}

TEST_F(Create, OscillatorsAndProgrammerSounds) {
    const auto text = [&] { return said(projectChanges(doc->savedProject(), doc->fev())); };
    step([&] { createOscillator(*doc, 1, FevOscillatorType::SQUARE, 220); });
    EXPECT_EQ(doc->shown(), (FmodPlace{FmodPlace::Definition, 1, 2}));
    EXPECT_EQ(text(), QStringList{"created waveform sound definition /a/Both / waveform oscillator"});
    const FevFile was = doc->fev();
    const FmodPlace tone{FmodPlace::Definition, 1, 2};
    ASSERT_EQ(doc->set({tone}, setting("waveform", "frequency"), 1000), "");
    ASSERT_EQ(doc->set({tone}, setting("waveform", "shape"), 4), "");
    EXPECT_EQ(said(projectChanges(was, doc->fev())), (QStringList{"sound definition /a/Both / waveform oscillator: Shape square > triangle",
                                                                   "sound definition /a/Both / waveform oscillator: Frequency 220 Hz > 1000 Hz"}));
    // A file has no shape.
    EXPECT_FALSE(doc->value({FmodPlace::Definition, 1, 0}, setting("waveform", "shape")));
    EXPECT_TRUE(doc->value({FmodPlace::Definition, 1, 0}, setting("waveform", "weight")));
    doc->undoStack().setIndex(0);
    // An event that plays one of the game's sounds is no simple one, until it no longer does.
    EXPECT_EQ(ev(0).event_type, FevEventType::SIMPLE);
    step([&] { createProgrammerSound(*doc, 0); });
    EXPECT_EQ(ev(0).event_type, FevEventType::COMPLEX);
    EXPECT_EQ(text(), QStringList{"created waveform sound definition /a/Flat / waveform programmer sound"});
    step([&] { deleteWaveform(*doc, 0, 1); });
    EXPECT_EQ(ev(0).event_type, FevEventType::SIMPLE);
    EXPECT_EQ(doc->bytes(), original);
}

TEST_F(Create, ReverbDefinitions) {
    const auto& all = doc->fev().reverb_definitions;
    const auto text = [&] { return said(projectChanges(doc->savedProject(), doc->fev())); };
    EXPECT_EQ(step([&] { createReverb(*doc, "Hall", 8); }), QStringList{"+reverb Hall"});
    EXPECT_EQ(doc->shown(), (FmodPlace{FmodPlace::Reverb, 0}));
    EXPECT_EQ(all[0].decay_time, 3.92f);
    EXPECT_EQ(text(), QStringList{"created reverb definition Hall"});
    fails([&] { createReverb(*doc, "hall", 1); });
    fails([&] { createReverb(*doc, "", 1); });
    step([&] { duplicateReverb(*doc, 0); });
    EXPECT_EQ(all[1].name, "Hall 2");
    step([&] { createReverb(*doc, "Cave", 9); });

    const FevFile was = doc->fev();
    const auto since = [&] { return said(projectChanges(was, doc->fev())); };
    const int here = doc->undoStack().index();
    step([&] { renameReverb(*doc, 2, "Den"); });
    EXPECT_EQ(since(), QStringList{"renamed reverb definition Den from Cave"});
    step([&] { ASSERT_EQ(doc->set({{FmodPlace::Reverb, 2}}, setting("reverb", "room LF"), -500), ""); });
    EXPECT_EQ(all[2].room_lf_b, -500);  // the file has it twice
    EXPECT_TRUE(doc->undoStack().command(doc->undoStack().index() - 1)->text() == "Room LF");
    doc->undoStack().setIndex(here);
    step([&] { setReverbPreset(*doc, 1, 1); });
    EXPECT_EQ(all[1].name, "Hall 2");
    EXPECT_EQ(all[1].decay_time, 1.49f);
    EXPECT_TRUE(since().contains("reverb Hall 2: Decay time 3.92 s > 1.49 s"));
    EXPECT_FALSE(since().join(" ").contains("environment"));  // no setting of Designer's
    doc->undoStack().setIndex(here);
    step([&] { moveBy(*doc, {FmodPlace::Reverb, 2}, {}, -1, -1); });
    EXPECT_EQ(all[1].name, "Cave");
    EXPECT_EQ(since(), QStringList{"moved reverb definition (all)"});
    EXPECT_FALSE(canMoveBy(*doc, {FmodPlace::Reverb, 0}, {}, -1, -1));
    EXPECT_FALSE(canMoveBy(*doc, {FmodPlace::Reverb, -1}, {}, -1, 1));
    doc->undoStack().setIndex(here);
    step([&] { deleteReverb(*doc, 0); });
    EXPECT_EQ(since(), QStringList{"deleted reverb definition Hall"});
}

TEST_F(Create, SoundDefinitions) {
    const auto flat = [&] { return std::vector<FevWaveform>{waveformFor(*doc, "Test_Bank", 0)}; };
    EXPECT_EQ(step([&] { createDefinition(*doc, "/a/New", flat()); }), QStringList{"+sound definition /a/New"});
    EXPECT_EQ(doc->shown().index, 2);  // behind the others of its folder
    EXPECT_EQ(plays("Root/Effects/Hum"), "/Tone");
    EXPECT_EQ(std::get<FevWavetableParams>(doc->fev().sound_definitions[2].waveforms[0].params).filename, "sounds/Flat.wav");
    step([&] { createDefinition(*doc, "/a/b/Deep", {}); });
    EXPECT_EQ(doc->shown().index, 0);
    EXPECT_EQ(plays("Root/Effects/Bang"), "/a/Flat");
    step([&] { renameDefinition(*doc, 1, "/z/Flat"); });
    EXPECT_EQ(plays("Root/Effects/Bang"), "/z/Flat");
    EXPECT_EQ(plays("Root/Effects/Hum"), "/Tone");
    step([&] { duplicateDefinition(*doc, doc->shown().index); });
    EXPECT_EQ(doc->fev().sound_definitions[size_t(doc->shown().index)].name, "/z/Flat 2");
    step([&] { renameFolder(*doc, "/a/", "/z/x/"); });
    EXPECT_EQ(definitionsIn(*doc, "/a/").size(), 0);
    EXPECT_EQ(definitionsIn(*doc, "/z/x/").size(), 3);
    EXPECT_EQ(plays("Root/Effects/Bang"), "/z/Flat");
    step([&] { moveDefinitions(*doc, definitionsIn(*doc, "/z/x/"), "/"); });
    EXPECT_EQ(definitionsIn(*doc, "/z/").size(), 2);
    fails([&] { renameFolder(*doc, "/z/", "/z/y/"); });
    fails([&] { createDefinition(*doc, "/TONE", {}); });
    fails([&] { createDefinition(*doc, "x", {}); });
    fails([&] { createDefinition(*doc, "/x/", {}); });
    const auto z = definitionsIn(*doc, "/z/");
    EXPECT_EQ(definitionUsers(*doc, z), QStringList{"Event Root/Effects/Bang"});
    step([&] { deleteDefinitions(*doc, z); });
    EXPECT_TRUE(find("Root/Effects/Bang").layers[0].sound_instances.empty());
    EXPECT_EQ(plays("Root/Effects/Hum"), "/Tone");
    while (doc->undoStack().canUndo()) doc->undoStack().undo();
    EXPECT_EQ(doc->bytes(), original);
}

TEST_F(Create, Waveforms) {
    step([&] { createWaveform(*doc, 0, "test_bank", 2); });
    EXPECT_EQ(doc->shown(), (FmodPlace{FmodPlace::Definition, 0, 1}));
    const auto& t = std::get<FevWavetableParams>(doc->fev().sound_definitions[0].waveforms[1].params);
    EXPECT_EQ(t.filename, "sounds/Tone.wav");
    EXPECT_EQ(t.bank_name, "Test_Bank");
    EXPECT_EQ(t.length_ms, lengths[2]);
    step([&] { createSilence(*doc, 0); });
    step([&] { moveBy(*doc, {FmodPlace::Definition, 0, 2}, {}, -1, -1); });
    EXPECT_EQ(doc->fev().sound_definitions[0].waveforms[1].type, FevWaveformType::DONT_PLAY);
    step([&] { deleteWaveform(*doc, 0, 0); });
    EXPECT_EQ(doc->fev().sound_definitions[0].waveforms.size(), 2u);
}

TEST_F(Create, Categories) {
    // master 0, SFX 1
    step([&] { createCategory(*doc, 1, "Creatures"); });
    EXPECT_EQ(doc->categoryPath(2), "SFX/Creatures");
    step([&] { setCategory(*doc, {1}, 2); });
    EXPECT_EQ(ev(1).category, "SFX/Creatures");
    step([&] { renameCategory(*doc, 1, "Sounds"); });
    EXPECT_EQ(ev(1).category, "Sounds/Creatures");
    EXPECT_EQ(ev(0).category, "Sounds");
    EXPECT_EQ(categoryUsers(*doc, 1).size(), 2);
    step([&] { createCategory(*doc, 0, "music"); });
    step([&] { moveBy(*doc, doc->shown(), {}, -1, -1); });
    EXPECT_EQ(doc->categoryPath(1), "music");
    fails([&] { renameCategory(*doc, 1, "x"); });
    fails([&] { deleteCategory(*doc, 1); });
    fails([&] { deleteCategory(*doc, 0); });
    step([&] { deleteCategory(*doc, 3); });
    EXPECT_EQ(ev(1).category, "Sounds");
    // No event is left directly in master.
    fails([&] { deleteCategory(*doc, 2); });
    fails([&] { deleteCategory(*doc, 2, 2); });
    fails([&] { deleteCategory(*doc, 2, 0); });
    EXPECT_EQ(eventCategories(*doc, 2), QList<int>{1});
    step([&] { deleteCategory(*doc, 2, 1); });
    EXPECT_EQ(ev(0).category, "music");
    EXPECT_EQ(ev(1).category, "music");
    fails([&] { setCategory(*doc, {0, 1}, 0); });
    step([&] { createCategory(*doc, 1, "Deep"); });
    step([&] { setCategory(*doc, {1}, 2); });
    EXPECT_EQ(ev(1).category, "music/Deep");
    fails([&] { createCategory(*doc, 0, "Master"); });
}

TEST_F(Create, UserProperties) {
    std::vector<FevUserProperty> p{{"count", FevUserPropertyType::INTEGER, uint32_t(7)},
                                   {"share", FevUserPropertyType::FLOAT, 0.5f},
                                   {"note", FevUserPropertyType::STRING, std::string("a b")}};
    step([&] { setUserProperties(*doc, event(0), p); });
    EXPECT_EQ(ev(0).event_type, FevEventType::COMPLEX);
    EXPECT_EQ(std::get<std::string>(ev(0).user_properties[2].value), "a b");
    step([&] { setUserProperties(*doc, {FmodPlace::Group, 1}, p); });
    p.push_back(p[0]);
    fails([&] { setUserProperties(*doc, event(1), p); });
    step([&] { setUserProperties(*doc, event(0), {}); });
    EXPECT_EQ(ev(0).event_type, FevEventType::SIMPLE);
}

TEST_F(Create, SoundsInTheBank) {
    const auto flat = doc->banks().sample("Test_Bank", 0).audio;
    auto a = planAddition(*doc, "Test_Bank", TEST_DATA "/tone.mp2", "Loud.wav");
    EXPECT_FALSE(a.wholeBank);
    EXPECT_EQ(a.source, "sounds/Loud.wav");
    step([&] { addSound(*doc, a, "/Loud"); });
    const auto& samples = doc->banks().header("Test_Bank").samples;
    ASSERT_EQ(samples.size(), 4u);
    EXPECT_EQ(samples[1].name, "Loud");  // between Flat and Quiet
    EXPECT_EQ(samples[2].name, "Quiet");
    EXPECT_EQ(std::get<FevWavetableParams>(doc->fev().sound_definitions[1].waveforms[1].params).bank_sample_index, 2u);
    EXPECT_EQ(doc->filesToSave(doc->path()).size(), 2);
    EXPECT_EQ(doc->banks().added("Test_Bank"), std::vector<uint32_t>{1});
    fails([&] { planAddition(*doc, "Test_Bank", TEST_DATA "/tone.mp2", "loud.ogg"); });
    doc->undoStack().undo();
    EXPECT_EQ(doc->banks().header("Test_Bank").samples.size(), 3u);
    EXPECT_FALSE(doc->banks().isChanged("Test_Bank"));
    doc->undoStack().redo();
    doc->save(doc->path());
    EXPECT_FALSE(doc->banks().isChanged("Test_Bank"));

    auto again = FmodDocument::open(doc->path());
    EXPECT_EQ(again->banks().header("Test_Bank").samples.size(), 4u);
    EXPECT_EQ(*again->banks().sample("Test_Bank", 1).audio, a.sound.audio);
    EXPECT_EQ(*again->banks().sample("Test_Bank", 0).audio, *flat);
    // Both files have the checksum of the four files' names.
    const auto sum = fsb_bank_checksum(std::vector<std::string>{"sounds/Flat.wav", "sounds/Loud.wav", "sounds/Quiet.wav", "sounds/Tone.wav"});
    EXPECT_EQ(again->fev().banks[0].fsb_checksum[0], sum[0]);
    EXPECT_EQ(again->fev().banks[0].fsb_checksum[1], sum[1]);
    EXPECT_EQ(again->banks().header("Test_Bank").bank_checksums[0], sum[0]);
    // Undone after saving and saved again: the same sounds as before in both.
    doc->undoStack().undo();
    EXPECT_TRUE(doc->banks().isChanged("Test_Bank"));
    EXPECT_EQ(doc->banks().removed("Test_Bank").size(), 1u);
    doc->save(doc->path());
    EXPECT_EQ(readFile(doc->path()), original);
    EXPECT_EQ(FmodDocument::open(doc->path())->banks().header("Test_Bank").samples.size(), 3u);

    // Used ones stay.
    EXPECT_TRUE(fails([&] { deleteSample(*doc, "Test_Bank", 1); }).contains("/a/Both"));
    doc->undoStack().redo();
    deleteDefinitions(*doc, {doc->fev().sound_definitions[2].name == "/Loud" ? 2 : 3});
    step([&] { deleteSample(*doc, "Test_Bank", 1); });
    EXPECT_EQ(doc->bytes(), original);
    EXPECT_EQ(doc->banks().header("Test_Bank").samples[1].name, "Quiet");
}

TEST_F(Create, WavBesideMpegMakesTheBankPcm) {
    const auto n = noise(3000);
    const auto a = planAddition(*doc, "Test_Bank", sound("Zoom.wav", wavFile(n)));
    ASSERT_TRUE(a.wholeBank);
    const auto tone = doc->banks().allFrames("Test_Bank", 2);
    step([&] { addSound(*doc, a, "/Zoom"); });
    EXPECT_EQ(doc->exportSample("Test_Bank", 3).samples, n.samples);
    EXPECT_EQ(doc->banks().allFrames("Test_Bank", 2).samples, tone.samples);
    doc->save(doc->path());
    for (const auto& s : FmodDocument::open(doc->path())->banks().header("Test_Bank").samples) EXPECT_EQ(s.mode & 0x210, 0x10u);
    doc->undoStack().undo();
    doc->save(doc->path());
    for (const auto& s : FmodDocument::open(doc->path())->banks().header("Test_Bank").samples) EXPECT_EQ(s.mode & 0x210, 0x200u);
}

TEST_F(Create, NewBank) {
    const auto a = planBank(*doc, "Extra", FevBankLoadMode::LOAD_INTO_MEMORY, TEST_DATA "/tone.mp2");
    step([&] { addSound(*doc, a, "/Extra"); });
    ASSERT_EQ(doc->fev().banks.size(), 2u);
    EXPECT_TRUE(doc->banks().isNew("Extra"));
    EXPECT_EQ(doc->banks().sound("Extra", 0)->pcm->rate, doc->banks().sound("Test_Bank", 0)->pcm->rate);
    doc->save(doc->path());
    EXPECT_FALSE(doc->banks().isNew("Extra"));
    EXPECT_TRUE(files().contains("Extra.fsb"));
    auto again = FmodDocument::open(doc->path());
    EXPECT_EQ(*again->banks().sample("extra", 0).audio, a.sound.audio);
    EXPECT_EQ(again->fev().banks[1].fsb_checksum[0], again->banks().header("Extra").bank_checksums[0]);
    fails([&] { planBank(*again, "Extra", FevBankLoadMode::LOAD_INTO_MEMORY, TEST_DATA "/tone.mp2"); });
    fails([&] { deleteBank(*doc, "Extra"); });
    deleteDefinitions(*doc, {definitionsIn(*doc, "/Extra")});
    fails([&] { deleteSample(*doc, "Extra", 0); });
    step([&] { deleteBank(*doc, "Extra"); });
    EXPECT_EQ(doc->bytes(), original);
}

TEST_F(Create, BanksOfOtherProjectsStay) {
    put(dir.filePath("Other.fev"), original);
    EXPECT_TRUE(fails([&] { planAddition(*doc, "Test_Bank", TEST_DATA "/tone.mp2", "Loud.wav"); }).contains("Other.fev"));
}

TEST_F(Create, DuplicateDocumentKeepsNewSounds) {
    addSound(*doc, planBank(*doc, "Extra", FevBankLoadMode::LOAD_INTO_MEMORY, TEST_DATA "/tone.mp2"), "/Extra");
    auto copy = doc->duplicate();
    QTemporaryDir other;
    copy->save(other.filePath("Copy.fev"));
    EXPECT_EQ(QDir(other.path()).entryList(QDir::Files, QDir::Name), (QStringList{"Copy.fev", "Extra.fsb"}));
}

TEST(SoundEncoder, EncodesWithFfmpeg) {
    const QString ffmpeg = findFfmpeg();
    if (ffmpeg.isEmpty()) GTEST_SKIP() << "ffmpeg is not installed";
    QTemporaryDir dir;
    put(dir.filePath("n.wav"), wavFile(noise(44100, 2, 44100)));
    const MpegSettings s{128, 32000, 1};
    const auto sound = fsb_sound_from_mpeg(bytesOf(encodeMpeg(ffmpeg, dir.filePath("n.wav"), s)));
    EXPECT_EQ(sound.mpeg_layer, 2);
    EXPECT_EQ(sound.rate, 32000u);
    EXPECT_EQ(sound.channels, 1);
    EXPECT_EQ(usualEncoding(std::vector<FsbSampleHeader>{fsb_new_sample("n.wav", sound)}), s);
    put(dir.filePath("bad.wav"), "nothing");
    EXPECT_THROW(encodeMpeg(ffmpeg, dir.filePath("bad.wav"), s), std::runtime_error);
}

TEST_F(Create, ListsWhatBecameOfEachObject) {
    const auto list = [&](bool minor = false) { return said(projectChanges(doc->savedProject(), doc->fev()), minor); };
    const auto undo = [&] { while (doc->undoStack().canUndo()) doc->undoStack().undo(); };
    EXPECT_TRUE(list().isEmpty());
    renameEvent(*doc, 1, "Buzz");
    EXPECT_EQ(list(), QStringList{"renamed event Root/Effects/Buzz from Hum"});
    ASSERT_EQ(doc->set({event(1)}, setting("event", "volume"), 0.5), "");
    EXPECT_EQ(list(), (QStringList{"renamed event Root/Effects/Buzz from Hum", "Root/Effects/Buzz: Volume 0 dB > -6.0206 dB"}));
    undo();
    renameGroup(*doc, 1, "FX");
    EXPECT_EQ(list(), QStringList{"renamed event group Root/FX from Effects"});
    createGroup(*doc, 0, "New");
    moveEvents(*doc, {0}, 2);
    EXPECT_EQ(list(), (QStringList{"renamed event group Root/FX from Effects", "created event group Root/New", "moved event Root/New/Bang from Root/Effects/Bang"})) << list().join("\n").toStdString();
    undo();
    moveGroup(*doc, 1, -1);
    EXPECT_EQ(list(), QStringList{"moved event group Effects from Root/Effects"});
    undo();
    moveBy(*doc, event(0), {}, -1, 1);
    EXPECT_EQ(list(), QStringList{"moved event Root/Effects"});
    undo();
    // Definitions: the events that play them are not in the list for it.
    renameDefinition(*doc, 0, "/b/Flat");
    EXPECT_EQ(list(), QStringList{"moved sound definition /b/Flat from /a/Flat"});
    ASSERT_EQ(doc->set({definition(1)}, setting("sound definition", "volume"), 0.5), "");
    EXPECT_EQ(list().size(), 2) << list().join("\n").toStdString();
    undo();
    renameDefinition(*doc, 2, "/Sound");
    createDefinition(*doc, "/Tone", {});
    // Its name is another one's now: told as it is in the file.
    EXPECT_FALSE(list().isEmpty());
    undo();
    deleteDefinitions(*doc, {0});
    EXPECT_EQ(list(), (QStringList{"deleted sound definition /a/Flat", "deleted sound Root/Effects/Bang / layer 1 / sound /a/Flat"})) << list().join("\n").toStdString();
    undo();
    // Layers and parameters.
    createLayer(*doc, 1);
    createSound(*doc, 1, 1, 0);
    EXPECT_EQ(list(), QStringList{"created layer Root/Effects/Hum / layer 2"});
    moveBy(*doc, {FmodPlace::Event, 1, 1}, "layer", -1, -1);
    EXPECT_EQ(list(), QStringList{"created layer Root/Effects/Hum / layer 1"});
    renameParameter(*doc, 1, 0, "far");
    EXPECT_TRUE(list().contains("renamed parameter Root/Effects/Hum / parameter far from (distance)")) << list().join("\n").toStdString();
    undo();
    deleteEffect(*doc, 1, 0, 1);
    EXPECT_EQ(list().size(), 1) << list().join("\n").toStdString();
    EXPECT_EQ(list()[0], "deleted effect Root/Effects/Hum / layer 1 / effect FMOD Lowpass Simple");
    createEffect(*doc, 1, 0, 4, 0);
    EXPECT_TRUE(list().contains("created effect Root/Effects/Hum / layer 1 / effect Occlusion")) << list().join("\n").toStdString();
    EXPECT_EQ(list().size(), 2);
    undo();
    moveBy(*doc, {FmodPlace::Event, 1, 0}, "effect", 0, 1);
    EXPECT_EQ(list(), QStringList{"moved effect Root/Effects/Hum / layer 1"});
    undo();
    // Categories.
    createCategory(*doc, 1, "Sub");
    setCategory(*doc, {1}, 2);
    EXPECT_EQ(list(), (QStringList{"created category SFX/Sub", "Root/Effects/Hum: category SFX > SFX/Sub"})) << list().join("\n").toStdString();
    undo();
    renameCategory(*doc, 1, "Sounds");
    EXPECT_EQ(list(), QStringList{"renamed category Sounds from SFX"});
    undo();
    // A sound before others gives them other numbers.
    addSound(*doc, planAddition(*doc, "Test_Bank", TEST_DATA "/tone.mp2", "Loud.wav"), {});
    EXPECT_TRUE(list().isEmpty()) << list().join("\n").toStdString();
    EXPECT_EQ(list(true).size(), 3) << list(true).join("\n").toStdString();  // Quiet, Tone, and the bank's checksum
    addSound(*doc, planBank(*doc, "Extra", FevBankLoadMode::LOAD_INTO_MEMORY, TEST_DATA "/tone.mp2"), "/Extra");
    EXPECT_EQ(list(), (QStringList{"created sound definition /Extra", "created bank Extra"})) << list().join("\n").toStdString();
}

TEST_F(Create, TheReviewShowsObjectsFirst) {
    renameEvent(*doc, 0, "Bing");
    createEvent(*doc, 1, "More", 1);
    deleteEvents(*doc, {1});
    addSound(*doc, planAddition(*doc, "Test_Bank", TEST_DATA "/tone.mp2", "Loud.wav"), "/Loud");
    QStringList groups;
    QTimer::singleShot(0, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        ASSERT_TRUE(dialog);
        auto* t = dialog->findChild<QTreeWidget*>("Changes");
        for (int i = 0; i < t->topLevelItemCount(); ++i) groups << t->topLevelItem(i)->text(0) + (t->topLevelItem(i)->isExpanded() ? "" : " closed");
        dialog->reject();
    });
    bool all = false;
    EXPECT_FALSE(askReview(nullptr, *doc, doc->path(), all));
    EXPECT_EQ(groups.mid(0, 4), (QStringList{"Files (2)", "Created (3)", "Deleted (1)", "Renamed (1)"}).replaceInStrings("Files (2)", "Files")) << groups.join("; ").toStdString();
    for (const auto& g : groups.mid(4)) EXPECT_TRUE(g.startsWith("Minor") && g.endsWith("closed")) << g.toStdString();
}

TEST_F(CreateWindow, EventsFromTheMenu) {
    name = "Boom";
    choice = "/a/Both";
    ASSERT_TRUE(run("Events", "Effects", "New simple event…"));
    EXPECT_EQ(current(), "Boom");
    EXPECT_TRUE(item("Events (3)", "Boom"));
    EXPECT_EQ(property("Sound: /a/Both")->data(0, Qt::DisplayRole).toString(), "Sound: /a/Both");
    name = "Boom 1";
    ASSERT_TRUE(run("Events", "Boom", "Rename…"));
    EXPECT_EQ(offered, "Boom");
    EXPECT_EQ(current(), "Boom 1");
    ASSERT_TRUE(run("Events", "Boom 1", "Duplicate"));
    EXPECT_EQ(current(), "Boom 2");
    ASSERT_TRUE(run("Events", "Boom 2", "Move up"));
    choice = "SFX";
    ASSERT_TRUE(run("Events", "Boom 2", "Category…"));
    EXPECT_EQ(property("Category")->text(1), "SFX");
    yes = false;
    ASSERT_TRUE(run("Events", "Boom 2", "Delete…"));
    EXPECT_EQ(list, QStringList{"Root/Effects/Boom 2"});
    EXPECT_TRUE(item("Events", "Boom 2"));
    yes = true;
    ASSERT_TRUE(run("Events", "Boom 2", "Delete…"));
    EXPECT_FALSE(item("Events", "Boom 2"));
    EXPECT_EQ(current(), "Effects");
    // The same name twice is refused with a reason.
    name = "Bang";
    ASSERT_TRUE(run("Events", "Boom 1", "Rename…"));
    EXPECT_EQ(errors.size(), 1);
    // Cancelled questions do nothing.
    const int steps = document().undoStack().index();
    name.reset();
    choice = "nothing";
    for (const char* a : {"Rename…", "Move to…", "Category…", "New parameter…"}) ASSERT_TRUE(run("Events", "Bang", a)) << a;
    EXPECT_EQ(document().undoStack().index(), steps);
    while (document().undoStack().canUndo()) document().undoStack().undo();
    QApplication::processEvents();
    EXPECT_EQ(document().bytes(), original);
    EXPECT_TRUE(item("Events (2)", "Bang"));
}

TEST_F(CreateWindow, TheTreeStaysAsItWas) {
    item("Sound definitions", "a")->setExpanded(true);
    item("Events", "Effects")->setExpanded(false);
    view()->tree()->setCurrentItem(item("Sound definitions", "Both"));
    renameEvent(document(), 0, "Bing");
    QApplication::processEvents();
    EXPECT_TRUE(item("Sound definitions", "a")->isExpanded());
    // The event is shown, though its group was closed.
    EXPECT_EQ(current(), "Bing");
    document().undoStack().undo();
    QApplication::processEvents();
    EXPECT_EQ(current(), "Bang");
}

TEST_F(CreateWindow, PartsFromTheMenu) {
    view()->tree()->setCurrentItem(item("Events", "Hum"));
    ASSERT_TRUE(run(item("Events", "Hum"), "New layer"));
    choice = "/a/Flat";
    ASSERT_TRUE(run(property("Layer 2"), "Add sound…"));
    ASSERT_TRUE(property("Sound: /a/Flat"));
    choice = "3D Pan Level";
    ASSERT_TRUE(run(property("Layer 2"), "Add effect…"));
    EXPECT_TRUE(list.contains("FMOD Chorus"));
    EXPECT_FALSE(list.contains("Pan"));            // only of events in 2D
    EXPECT_FALSE(list.contains("FMOD IT Echo"));   // Designer does not have it
    auto* effect = property("Effect: 3D Pan Level");
    ASSERT_TRUE(effect);
    CurveQuestion asked;
    view()->askCurve = [&](const CurveQuestion& q) {
        asked = q;
        auto p = q.points;
        p.push_back({1, 0.25f, FevCurveShape::LINEAR});
        return std::optional(p);
    };
    // A setting inside it belongs to it.
    ASSERT_TRUE(run(effect->child(0), "Edit curve…"));
    EXPECT_EQ(asked.title, "3D Pan Level");
    EXPECT_EQ(asked.parameter, "The position follows the parameter (distance): 0 is 0, 1 is 50.");
    const auto layers = [&]() -> const std::vector<FevLayer>& { return document().fev().event_groups[0].subgroups[0].events[1].layers; };
    EXPECT_EQ(layers()[1].effect_envelopes[0].points.size(), 2u);
    ASSERT_TRUE(run(property("Effect: 3D Pan Level"), "Mute"));
    EXPECT_TRUE(layers()[1].effect_envelopes[0].envelope_flags & 1);
    EXPECT_FALSE(run(property("Effect: 3D Pan Level"), "Even steps"));
    ASSERT_TRUE(run(property("Effect: 3D Pan Level"), "Delete effect"));
    // Each curve of an effect says what it is for, in its unit.
    choice = "FMOD Chorus";
    ASSERT_TRUE(run(property("Layer 2"), "Add effect…"));
    ASSERT_TRUE(run(property("Effect: FMOD Chorus: Delay"), "Edit curve…"));
    EXPECT_EQ(asked.title, "FMOD Chorus: Delay");
    EXPECT_EQ(asked.value, "Delay (ms)");
    EXPECT_FLOAT_EQ(float(asked.shown(asked.points[0].value)), 40);
    ASSERT_TRUE(run(property("Effect: FMOD Chorus: Rate"), "Delete effect"));
    EXPECT_TRUE(layers()[1].effect_envelopes.empty());
    choice = "FMOD Highpass";
    ASSERT_TRUE(run(property("Layer 2"), "Add effect…"));
    ASSERT_TRUE(run(property("Effect: FMOD Highpass: Cutoff frequency"), "Even steps"));
    EXPECT_EQ(layers()[1].effect_envelopes[0].enabled, 0);
    ASSERT_TRUE(run(property("Effect: FMOD Highpass: Cutoff frequency"), "Steps of octaves"));
    ASSERT_TRUE(run(property("Effect: FMOD Highpass: Resonance"), "Delete effect"));
    choice = "Layer 1";
    ASSERT_TRUE(run(property("Sound: /a/Flat"), "Move to layer…"));
    EXPECT_EQ(layers()[0].sound_instances.size(), 2u);
    ASSERT_TRUE(run(property("Layer 2"), "Delete layer"));
    EXPECT_EQ(layers().size(), 1u);
    EXPECT_FALSE(run(property("Layer 1"), "Delete layer"));
    // A parameter in use says for what.
    ASSERT_TRUE(run(property("Parameter: (distance)"), "Delete parameter"));
    EXPECT_EQ(list.size(), 3);
    EXPECT_TRUE(document().fev().event_groups[0].subgroups[0].events[1].parameters.empty());
}

TEST_F(CreateWindow, TonesGameSoundsAndReverbsFromTheMenu) {
    const auto& f = document().fev();
    choice = "saw up";
    ASSERT_TRUE(run("Sound definitions", "Flat", "Add oscillator…"));
    EXPECT_EQ(current(), "oscillator");
    ASSERT_TRUE(property("Frequency"));
    EXPECT_EQ(property("Frequency")->text(1), "440 Hz");
    EXPECT_EQ(property("Shape")->text(1), "saw up");
    EXPECT_TRUE(property("Shape")->flags() & Qt::ItemIsEditable);
    ASSERT_TRUE(run("Sound definitions", "Flat", "Add programmer sound"));
    EXPECT_TRUE(warning.contains("The game has to hand FMOD the sound") && warning.contains("The 1.10.64 client never does"));
    EXPECT_EQ(current(), "programmer sound");
    ASSERT_TRUE(property("Sound"));
    EXPECT_TRUE(property("Sound")->text(1).startsWith("whatever the game hands to FMOD"));
    // The event that plays it says so as well.
    view()->tree()->setCurrentItem(item("Events", "Bang"));
    EXPECT_TRUE(view()->findChild<QLabel*>("Notes")->text().contains("the game supplies it"));

    auto* top = item("Reverb definitions", "Reverb definitions (0)");
    ASSERT_TRUE(top);
    choice = "Cave";
    name = "Deep";
    ASSERT_TRUE(run(top, "New reverb definition…"));
    EXPECT_EQ(offered, "Cave");
    EXPECT_EQ(current(), "Deep");
    EXPECT_EQ(property("Decay time")->text(1), "2.91 s");
    EXPECT_EQ(property("Room")->text(1), "-1000 mB");
    EXPECT_TRUE(view()->findChild<QLabel*>("Hint")->text().contains("only heard when the game asks FMOD for it by its name. The 1.10.64 client never does"));
    choice = "Room";
    ASSERT_TRUE(run(view()->tree()->currentItem(), "Preset…"));
    EXPECT_EQ(property("Decay time")->text(1), "0.4 s");
    name = "Small";
    ASSERT_TRUE(run(view()->tree()->currentItem(), "Rename…"));
    EXPECT_EQ(f.reverb_definitions.at(0).name, "Small");
    ASSERT_TRUE(run(view()->tree()->currentItem(), "Duplicate"));
    ASSERT_TRUE(run(view()->tree()->currentItem(), "Move up"));
    EXPECT_EQ(f.reverb_definitions.at(0).name, "Small 2");
    ASSERT_TRUE(run(view()->tree()->currentItem(), "Delete"));
    EXPECT_EQ(f.reverb_definitions.size(), 1u);
}

TEST_F(CreateWindow, DefinitionsAndSoundsFromTheMenu) {
    name = "/a/Third";
    ASSERT_TRUE(run("Sound definitions", "a", "New sound definition…"));
    EXPECT_EQ(current(), "Third");
    choice = "Test_Bank / Tone";
    ASSERT_TRUE(run("Sound definitions", "Third", "Add waveform…"));
    EXPECT_EQ(current(), "Tone.wav");
    ASSERT_TRUE(run("Sound definitions", "Third", "Add silence"));
    ASSERT_TRUE(run("Sound definitions", "Flat", "Delete…"));
    EXPECT_EQ(list, QStringList{"Event Root/Effects/Bang"});
    name = "/b";
    ASSERT_TRUE(run("Sound definitions", "a", "Rename folder…"));
    EXPECT_TRUE(item("Sound definitions", "b"));
    EXPECT_FALSE(item("Sound definitions", "a"));

    view()->askSound = [] { return QString(TEST_DATA "/tone.mp2"); };
    view()->askAddition = [&](const SoundAddition& a, QString& definition) { offered = a.name; definition = "/b/tone"; return true; };
    // "Tone" is there already.
    ASSERT_TRUE(run("Banks", "Test_Bank (3)", "Add sound…"));
    EXPECT_EQ(errors.size(), 1);
    ASSERT_TRUE(QFile::copy(TEST_DATA "/tone.mp2", sounds.filePath("Hey.mp2")));
    view()->askSound = [this] { return sounds.filePath("Hey.mp2"); };
    ASSERT_TRUE(run("Banks", "Test_Bank (3)", "Add sound…"));
    EXPECT_EQ(offered, "Hey");
    EXPECT_TRUE(item("Banks", "Test_Bank (4) *"));
    EXPECT_EQ(current(), "tone");
    EXPECT_FALSE(run("Banks", "nothing", "x"));
    ASSERT_TRUE(run("Banks", "Hey", "Delete sound"));
    EXPECT_TRUE(errors.last().contains("/b/tone")) << errors.last().toStdString();
    view()->askBank = [](BankQuestion& b) { b.name = "More"; return true; };
    view()->askAddition = [](const SoundAddition&, QString& definition) { definition.clear(); return true; };
    ASSERT_TRUE(run(item("Banks", "Banks (1)"), "New bank…"));
    EXPECT_TRUE(item("Banks", "More (1) *"));
    EXPECT_TRUE(w->save());
    EXPECT_TRUE(files().contains("More.fsb"));
    QApplication::processEvents();
    EXPECT_TRUE(item("Banks", "More (1)"));
}

TEST_F(CreateWindow, EncodesOnlyWhereItHelps) {
    view()->ffmpeg = findFfmpeg();
    if (view()->ffmpeg.isEmpty()) GTEST_SKIP() << "ffmpeg is not installed";
    int asked = 0;
    view()->askEncoding = [&](const QString&, const QString&, MpegSettings& s) { ++asked; EXPECT_EQ(s.rate, 22050); return Encode::Mpeg; };
    view()->askSound = [&] { return sound("Long.wav", wavFile(noise(20000))); };
    view()->askAddition = [&](const SoundAddition& a, QString&) { EXPECT_FALSE(a.wholeBank); return true; };
    ASSERT_TRUE(run("Banks", "Test_Bank (3)", "Add sound…"));
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(std::get<FevWavetableParams>(document().fev().sound_definitions.back().waveforms[0].params).filename, "sounds/Long.wav");
    // The same for another sound in place of one.
    view()->askSwap = [&](const SoundSwap& s) { EXPECT_EQ(s.file, "Long.wav"); EXPECT_EQ(s.sound.mpeg_layer, 2); return true; };
    view()->tree()->setCurrentItem(item("Banks", "Quiet"));
    view()->replaceSound();
    EXPECT_EQ(asked, 2);
    // An .mp2 file goes in as it is.
    ASSERT_TRUE(QFile::copy(TEST_DATA "/tone.mp2", sounds.filePath("Hey.mp2")));
    view()->askSound = [this] { return sounds.filePath("Hey.mp2"); };
    QApplication::processEvents();
    ASSERT_TRUE(run("Banks", "Test_Bank (4) *", "Add sound…"));
    EXPECT_EQ(asked, 2);
    EXPECT_TRUE(errors.isEmpty()) << errors.join("; ").toStdString();
}

// The shape of a piece is stored with the point at its end.
TEST(CurveEditor, ShapesAsInTheClient) {
    auto at = [](FevCurveShape first, FevCurveShape second, float from, float to, double x) {
        return EventCurve{0, {{0, from, first}, {1, to, second}}}.at(x);
    };
    using enum FevCurveShape;
    const struct { FevCurveShape shape; double quarter, half, threeQuarters; } known[] = {
        {LINEAR, 0.25, 0.5, 0.75}, {FLAT_ENDED, 0.15625, 0.5, 0.84375}, {LOG, 0.004549, 0.030289, 0.175925}, {FLAT_MIDDLE, 0.4375, 0.5, 0.5625}};
    for (const auto& k : known)
        for (auto other : {LINEAR, LOG}) {  // that of the first point has no effect
            EXPECT_NEAR(at(other, k.shape, 0, 1, 0.25), k.quarter, 1e-5);
            EXPECT_NEAR(at(other, k.shape, 0, 1, 0.5), k.half, 1e-5);
            EXPECT_NEAR(at(other, k.shape, 0, 1, 0.75), k.threeQuarters, 1e-5);
            EXPECT_NEAR(at(other, k.shape, 1, 0, 0.75), k.quarter, 1e-5);  // falling: the mirror image
            EXPECT_NEAR(at(other, k.shape, 0.5f, 0.5f, 0.3), 0.5, 1e-6);
        }
}

TEST(CurveEditor, PointsStayInOrder) {
    CurveEditor c;
    int edits = 0;
    QObject::connect(&c, &CurveEditor::edited, [&] { ++edits; });
    c.setPoints({{0, 1, FevCurveShape::LINEAR}, {1, 0, FevCurveShape::FLAT_ENDED}});
    c.add(0.5, 0.25);
    EXPECT_EQ(c.selected(), 1);
    EXPECT_EQ(c.points()[1].curve_shape, FevCurveShape::FLAT_ENDED);  // that of the piece it divides
    c.move(1, 2, -1);  // not past the next one
    EXPECT_EQ(c.points()[1].position, 1);
    EXPECT_EQ(c.points()[1].value, 0);
    c.move(0, 0.5, 0.5);
    EXPECT_EQ(c.points()[0].position, 0);
    c.remove(0);
    EXPECT_EQ(c.points().size(), 3u);
    c.remove(2);
    EXPECT_EQ(c.points().size(), 2u);
    EXPECT_EQ(edits, 4);
}

TEST_F(CreateWindow, DialogsOpen) {
    auto answer = [](bool ok) {
        QTimer::singleShot(0, [ok] {
            auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            ASSERT_TRUE(d);
            ok ? d->accept() : d->reject();
        });
    };
    answer(true);
    EXPECT_EQ(askName(nullptr, "T", "Name", "x", "note"), QString("x"));
    answer(false);
    EXPECT_FALSE(askName(nullptr, "T", "Name", "x", {}));
    answer(true);
    EXPECT_EQ(askChoice(nullptr, "T", "Of", {"a", "b"}, 1), 1);
    answer(true);
    EXPECT_TRUE(askWarning(nullptr, "T", "Text", {"a"}, "Delete"));
    CurveQuestion q{"Volume", "Value", "x", {{0, 0.123456f, FevCurveShape::LINEAR}, {0.333333f, 1, FevCurveShape::LOG}}};
    answer(true);
    const auto points = askCurve(nullptr, q);
    ASSERT_TRUE(points);
    EXPECT_EQ((*points)[0].value, q.points[0].value);  // opened and left alone
    EXPECT_EQ((*points)[1].position, q.points[1].position);
    MpegSettings s{160, 44100, 2};
    answer(true);
    EXPECT_EQ(askEncoding(nullptr, "a.wav", "B", s), Encode::Mpeg);
    EXPECT_EQ(s, (MpegSettings{160, 44100, 2}));
    BankQuestion b{"B"};
    answer(true);
    EXPECT_TRUE(askBank(nullptr, b));
    QString definition = "/x";
    answer(true);
    EXPECT_TRUE(askAddition(nullptr, planAddition(*doc, "Test_Bank", TEST_DATA "/tone.mp2", "Hey.wav"), definition));
    EXPECT_EQ(definition, "/x");
    const std::vector<FevUserProperty> properties{{"n", FevUserPropertyType::INTEGER, uint32_t(-3)}, {"s", FevUserPropertyType::STRING, std::string("t")}};
    QTimer::singleShot(0, [] { QApplication::activeModalWidget()->findChild<QDialogButtonBox*>()->accepted(); });
    const auto again = askUserProperties(nullptr, "P", properties);
    ASSERT_TRUE(again);
    EXPECT_EQ(std::get<uint32_t>((*again)[0].value), uint32_t(-3));
    EXPECT_EQ(std::get<std::string>((*again)[1].value), "t");
}

TEST(RealFmodCreate, EveryKindOfStepOnEveryProject) {
    NEEDS_CLIENT();
    int projects = 0, steps = 0, banks = 0;
    for (const QString& path : clientFiles("*.fev")) {
        ++projects;
        SCOPED_TRACE(path.toStdString());
        auto doc = FmodDocument::open(path);
        const QByteArray original = doc->bytes();
        const auto counts = [](const FevFile& f) {
            // A few files count more than they hold.
            auto n = fev_manifest_counts(f);
            for (const auto& m : f.manifest) n[m.type] = m.value - n[m.type];
            return n;
        };
        const auto off = counts(doc->fev());
        EXPECT_TRUE(said(projectChanges(doc->savedProject(), doc->fev())).isEmpty());
        // Does it, checks the file and what the program says about it, and undoes it.
        const auto check = [&](const char* what, const std::function<void()>& change, const QString& expected) {
            SCOPED_TRACE(what);
            const int before = doc->undoStack().index();
            ASSERT_NO_THROW(change());
            const QByteArray now = doc->bytes();
            EXPECT_NE(now, original);
            const FevFile there = reopened(now);
            EXPECT_TRUE(fmod_diff(fmod_tree(there), fmod_tree(doc->fev())).empty());
            EXPECT_EQ(counts(there), off);
            auto list = said(projectChanges(doc->savedProject(), doc->fev()));
            // The layers of an event follow its first parameter.
            if (std::string(what) == "new parameter") list.removeIf([](const QString& l) { return l.endsWith(": parameter none > new"); });
            EXPECT_EQ(list.size(), 1) << list.mid(0, 8).join("\n").toStdString();
            EXPECT_TRUE(list.value(0).startsWith(expected)) << list.value(0).toStdString();
            while (doc->undoStack().index() > before) doc->undoStack().undo();
            EXPECT_EQ(doc->bytes(), original);
            doc->undoStack().redo();
            while (doc->undoStack().canRedo()) doc->undoStack().redo();
            EXPECT_EQ(doc->bytes(), now);
            while (doc->undoStack().index() > before) doc->undoStack().undo();
            ++steps;
        };
        const int events = int(doc->eventCount()), groups = int(doc->groupCount()), definitions = int(doc->fev().sound_definitions.size());
        for (const int e : std::set<int>{0, events / 3, events / 2, events - 1}) {
            if (e < 0 || e >= events) continue;
            const FevEvent ev = doc->event(e);
            const QString p = doc->eventPath(e), name = QString::fromStdString(ev.name);
            check("rename event", [&] { renameEvent(*doc, e, "new name"); }, "renamed event ");
            check("duplicate event", [&] { duplicateEvent(*doc, e); }, "created event " + p.section('/', 0, -2));
            check("delete event", [&] { deleteEvents(*doc, {e}); }, "deleted event " + p);
            check("new event", [&] {
                createEvent(*doc, 0, "new event", definitions ? 0 : -1);
                EXPECT_FALSE(inMaster(*doc, doc->shown().index));
                EXPECT_TRUE(gameCheck(doc->fev(), path).problems.isEmpty());
            }, "created event ");
            check("new layer", [&] { createLayer(*doc, e); }, "created layer ");
            check("new parameter", [&] { createParameter(*doc, e, "new"); }, "created parameter ");
            if (ev.layers.size() > 1) check("delete layer", [&] { deleteLayer(*doc, e, 0); }, "deleted layer ");
            for (const auto& l : ev.layers)
                if (!l.effect_envelopes.empty()) {
                    const int at = int(&l - ev.layers.data());
                    check("delete effect", [&] { deleteEffect(*doc, e, at, 0); }, {});
                    for (size_t v = 0; v < l.effect_envelopes.size(); ++v) EXPECT_EQ(fixedCurve(*doc, e, at, int(v)), "");
                    break;
                }
        }
        // Every effect that the first event with a parameter can have.
        for (int e = 0; e < events; ++e) {
            if (doc->event(e).parameters.empty() || doc->event(e).layers.empty()) continue;
            const auto all = doc->event(e).layers[0].effect_envelopes;  // a copy: each step reads the project anew
            for (int t = 0; t < int(fev_effect_types().size()); ++t) {
                const std::string type = fev_effect_types()[size_t(t)].name;
                if (!wrongEffect(doc->event(e), t).isEmpty() || std::any_of(all.begin(), all.end(), [&](const auto& v) { return fev_effect_name(v, all) == type; })) continue;
                check(type.c_str(), [&] { createEffect(*doc, e, 0, t, 0); }, "created effect ");
            }
            break;
        }
        check("new reverb", [&] { createReverb(*doc, "new", 5); }, "created reverb definition new");
        for (const int g : std::set<int>{0, groups / 2, groups - 1}) {
            if (g < 0 || g >= groups) continue;
            const bool any = !doc->group(g).events.empty() || !doc->group(g).subgroups.empty();
            if (any) check("rename group", [&] { renameGroup(*doc, g, "new group"); }, "renamed event group ");
            check("new group", [&] { createGroup(*doc, g, "new group"); }, "created event group ");
        }
        for (const int d : std::set<int>{0, definitions / 3, definitions - 1}) {
            if (d < 0 || d >= definitions) continue;
            const QString name = QString::fromStdString(doc->fev().sound_definitions[size_t(d)].name);
            const auto used = definitionUsers(*doc, {d});
            check("rename definition", [&] { renameDefinition(*doc, d, name.left(name.lastIndexOf('/') + 1) + "new name"); }, "renamed sound definition ");
            check("duplicate definition", [&] { duplicateDefinition(*doc, d); }, "created sound definition ");
            check("oscillator", [&] { createOscillator(*doc, d, FevOscillatorType::NOISE, 440); }, "created waveform ");
            check("programmer sound", [&] { createProgrammerSound(*doc, d); }, "created waveform ");
            if (used.isEmpty()) check("delete definition", [&] { deleteDefinitions(*doc, {d}); }, "deleted sound definition " + name);
            // Moving it leaves every event with the sounds it had.
            std::vector<std::string> before;
            const auto played = [&] {
                std::vector<std::string> all;
                for (int e = 0; e < events; ++e)
                    for (const auto& l : doc->event(e).layers)
                        for (const auto& s : l.sound_instances) all.push_back(doc->fev().sound_definitions.at(s.sound_definition_index).name);
                return all;
            };
            before = played();
            moveDefinitions(*doc, {d}, "/0 new folder/");
            auto after = played();
            for (auto& n : after)
                if (n.starts_with("/0 new folder/")) n = name.toStdString();
            EXPECT_EQ(before, after);
            doc->undoStack().undo();
        }
        const int category = int(doc->categoryCount()) - 1;
        if (!isFixedCategory(*doc, category)) check("rename category", [&] { renameCategory(*doc, category, "new"); }, "renamed category ");
        check("new category", [&] { createCategory(*doc, 0, "new"); }, "created category new");

        // A sound into every bank, and out again.
        for (const auto& b : std::vector<FevBank>(doc->fev().banks)) {
            if (doc->banks().file(b.name).isEmpty()) continue;
            const auto samples = doc->banks().header(b.name).samples;
            const auto a = planAddition(*doc, b.name, TEST_DATA "/tone.mp2", "New sound.wav");
            if (a.wholeBank) continue;
            addSound(*doc, a, {});
            const auto checksum = [&] {
                for (const auto& x : doc->fev().banks)
                    if (x.name == b.name) return std::array<uint32_t, 2>{x.fsb_checksum[0], x.fsb_checksum[1]};
                return std::array<uint32_t, 2>{};
            };
            auto bytes = doc->banks().bytes(b.name, checksum());
            fsb_decrypt_any(bytes);
            const auto fsb = fsb_parse(bytes);
            ASSERT_EQ(fsb.samples.size(), samples.size() + 1);
            size_t k = 0;
            uint32_t added = 0;
            for (uint32_t i = 0; i < fsb.samples.size(); ++i) {
                if (doc->banks().added(b.name) == std::vector<uint32_t>{i}) { added = i; continue; }
                EXPECT_EQ(fsb.samples[i].name, samples[k].name);
                EXPECT_EQ(fsb.samples[i].length_samples, samples[k].length_samples);
                ++k;
            }
            deleteSample(*doc, b.name, added);
            EXPECT_EQ(doc->bytes(), original) << b.name;
            EXPECT_FALSE(doc->banks().isChanged(b.name));
            while (doc->undoStack().canUndo()) doc->undoStack().undo();
            ++banks;
        }
    }
    printf("  CREATE projects %d steps %d banks %d\n", projects, steps, banks);
}
