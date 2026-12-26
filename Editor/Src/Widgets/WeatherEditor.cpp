#include "Widgets/WeatherEditor.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Widget.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/AssetEditor.h"
#include "Scene/Scene.h"
#include "Weather/WeatherController.h"
#include "Weather/WeatherPreset.h"
#include <format>
#include <functional>

namespace Ailu::Editor
{
    using namespace UI;
    using namespace SceneManagement;
    struct WeatherEditor::Impl
    {
        Ref<Border> _root = MakeRef<Border>();
        VerticalBox *_layout = nullptr;
        ObjectAssetDropdown *_preset = nullptr;
        Text *_status = nullptr, *_readout = nullptr;
        InputBlock *_path = nullptr;
        CheckBox *_pause = nullptr, *_lock = nullptr, *_snow_tumbling = nullptr, *_snowflake_lighting = nullptr;
        WeatherState _draft;
        bool _refreshing = false;
        u64 _scene_runtime_id = 0;
        f32 _transition = 2.0f, _accumulation_rate = 0, _melt_rate = 0;
        Vector<std::pair<Slider *,std::function<f32()>>> _sliders;

        static Scene *ActiveScene() { return SceneMgr::Get().ActiveScene(); }
        void Status(const String &text) { _status->SetText(text,false); }
        WeatherController *Controller()
        {
            auto *scene = ActiveScene();
            if (!scene) { Status("No active Scene."); return nullptr; }
            return &scene->GetWeatherController();
        }
        void CompactRow(UIElement *control)
        {
            if (!control) return;
            while (control->GetParent() && control->GetParent() != _layout) control=control->GetParent();
            if (control->GetParent() == _layout)
                control->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 28.0f});
        }
        void RefreshDraft()
        {
            _refreshing=true;
            // Trigger the native slider/input pair synchronization, but do not mutate runtime during UI refresh.
            for (auto &[slider,value]:_sliders) slider->SetValue(value(),true);
            if (_snow_tumbling) _snow_tumbling->SetChecked(_draft._snow_3d_tumbling,false);
            if (_snowflake_lighting) _snowflake_lighting->SetChecked(_draft._snowflake_lighting,false);
            _refreshing=false;
        }
        void ApplyManual()
        {
            if (_refreshing) return;
            if (auto *controller=Controller())
            {
                controller->SetManualOverride(_draft);
                if (_lock->IsChecked()) controller->SetAccumulationLocked(true,_draft._snow_accumulation);
            }
        }
        void Field(const char *name, f32 lo, f32 hi, f32 WeatherState::*member, f32 display_scale=1.0f)
        {
            auto *slider = AddFloatSliderRow(_layout,name,lo,hi,_draft.*member*display_scale,[this,member,display_scale](f32 v)
                { _draft.*member=v/display_scale; ApplyManual(); });
            CompactRow(slider);
            slider->Name(String("Weather.")+name);
            _sliders.push_back({slider,[this,member,display_scale]{return _draft.*member*display_scale;}});
        }
        void Scalar(const char *name, f32 lo, f32 hi, f32 &value)
        {
            auto *ptr=&value;
            auto *slider=AddFloatSliderRow(_layout,name,lo,hi,value,[ptr](f32 v){*ptr=v;});
            CompactRow(slider);
            slider->Name(String("Weather.")+name);
            _sliders.push_back({slider,[ptr]{return *ptr;}});
        }
        void Button(const char *label, const char *text, std::function<void()> action)
        {
            auto *button=AddButtonRow(_layout,label,text);
            CompactRow(button);
            button->Name(String("Weather.")+text);
            button->OnMouseClick() += [action=std::move(action)](UIEvent &event){action();event._is_handled=true;};
        }
        void ApplyPreset(bool immediate)
        {
            auto *assets=AssetSystem::TryGet();
            auto *controller=Controller();
            if (!assets || !controller || _preset->GetSelectedGuid().IsEmpty()) { Status("Choose a weather preset."); return; }
            auto value=assets->LoadSnapshot<WeatherPreset>(_preset->GetSelectedGuid());
            if (!value) { Status("Could not load weather preset."); return; }
            const auto &settings=value->Settings();
            _draft=settings._state;
            _accumulation_rate=settings._accumulation_rate;
            _melt_rate=settings._melt_rate;
            _transition=settings._default_transition_seconds;
            RefreshDraft();
            controller->SetPreset(value,immediate ? 0.0f : -1.0f);
            Status("Applied " + settings._preset_name + ". Runtime only.");
        }
        void SavePreset()
        {
            auto *assets=AssetSystem::TryGet();
            if (!assets) { Status("Asset system unavailable."); return; }
            String uri=_path->GetContent();
            if (!uri.starts_with("project://") || !uri.ends_with(".alasset"))
            { Status("Use a new project://... .alasset URI."); return; }
            auto name=uri.substr(uri.find_last_of('/')+1);
            name.resize(name.size()-8);
            if (name.empty()) { Status("Preset name is empty."); return; }
            WeatherPresetSettings settings;
            settings._preset_name=name;
            settings._state=_draft;
            settings._default_transition_seconds=_transition;
            settings._accumulation_rate=_accumulation_rate;
            settings._melt_rate=_melt_rate;
            auto preset=MakeRef<WeatherPreset>(name);
            preset->SetSettings(settings);
            const auto result=assets->Authoring().CreateAndSave(uri,preset,false);
            if (!result) { Status(result._message.empty()?"Could not save new preset.":result._message); return; }
            _preset->RefreshItems();
            _preset->SetSelectedGuid(result._guid,false);
            Status("Saved new preset. Existing assets are not overwritten.");
        }
        Impl()
        {
            _root->Name("Weather.Root");
            _root->Thickness(0);
            _root->SetPadding(Padding(8.0f));
            auto *scroll=_root->AddChild<ScrollView>();
            scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill,ESizePolicy::kFill);
            _layout=scroll->AddChild<VerticalBox>();
            _layout->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill,ESizePolicy::kAuto);
            _layout->SetPadding(Padding(4.0f));

            AddSectionTitle(_layout,"Weather Preset");
            _preset=AddObjectAssetDropdownRow(_layout,"Preset",WeatherPreset::StaticType(),Guid::EmptyGuid(),true);
            CompactRow(_preset);
            _preset->Name("Weather.Preset");
            Button("Preset transition","Apply preset",[this]{ApplyPreset(false);});
            Button("No transition","Apply immediately",[this]{ApplyPreset(true);});
            Scalar("Transition seconds",0,30,_transition);
            Button("Current transition","Apply custom time",[this]{
                auto *assets=AssetSystem::TryGet(); auto *ctrl=Controller();
                if (!assets || !ctrl || _preset->GetSelectedGuid().IsEmpty()) return;
                const auto asset=assets->LoadSnapshot<WeatherPreset>(_preset->GetSelectedGuid());
                if (asset) { ctrl->SetPreset(asset,_transition); _draft=asset->Settings()._state; RefreshDraft(); Status("Applied custom transition."); }
            });
            _pause=AddCheckBoxRow(_layout,"Pause preview",false);
            CompactRow(_pause);
            _pause->_on_click += [this](bool b){if(auto *ctrl=Controller())ctrl->SetPaused(b);};
            AddSectionTitle(_layout,"Runtime Override");
            Button("Restore base","Clear runtime override",[this]{
                if(auto *c=Controller()){c->ClearOverride();_draft=c->State();RefreshDraft();_lock->SetChecked(false,false);Status("Restored authored cloud, fog and wind.");}
            });
            Field("Master weight",0,1,&WeatherState::_override_weight);
            Field("Temperature C",-30,40,&WeatherState::_temperature);
            Field("Humidity",0,1,&WeatherState::_humidity);
            Field("Precipitation",0,1,&WeatherState::_precipitation_rate);
            Field("Snow fraction",0,1,&WeatherState::_snow_fraction);
            Field("Snow accumulation",0,1,&WeatherState::_snow_accumulation);
            _lock=AddCheckBoxRow(_layout,"Lock accumulation",false);
            CompactRow(_lock);
            _lock->_on_click += [this](bool b){if(auto *ctrl=Controller())ctrl->SetAccumulationLocked(b,_draft._snow_accumulation);};
            AddSectionTitle(_layout,"Snowfall Appearance");
            Field("Density multiplier",0,Snowfall::kMaxDensityMultiplier,&WeatherState::_snow_particle_density_multiplier);
            Field("Flake size mm",Snowfall::kMinSizeMeters*1000.0f,Snowfall::kMaxSizeMeters*1000.0f,
                  &WeatherState::_snow_particle_size_m,1000.0f);
            Field("Fall speed m/s",Snowfall::kMinFallSpeedMps,Snowfall::kMaxFallSpeedMps,&WeatherState::_snow_fall_speed_mps);
            Field("Flutter amplitude cm",0,Snowfall::kMaxFlutterMeters*100.0f,&WeatherState::_snow_flutter_amplitude_m,100.0f);
            _snow_tumbling=AddCheckBoxRow(_layout,"3D flake tumbling",_draft._snow_3d_tumbling);
            CompactRow(_snow_tumbling);
            _snow_tumbling->Name("Weather.3D flake tumbling");
            _snow_tumbling->_on_click += [this](bool b){if(!_refreshing){_draft._snow_3d_tumbling=b;ApplyManual();}};
            _snowflake_lighting=AddCheckBoxRow(_layout,"Snowflake lighting",_draft._snowflake_lighting);
            CompactRow(_snowflake_lighting);
            _snowflake_lighting->Name("Weather.Snowflake lighting");
            _snowflake_lighting->_on_click += [this](bool b){if(!_refreshing){_draft._snowflake_lighting=b;ApplyManual();}};
            AddSectionTitle(_layout,"Atmosphere & Wind");
            Field("Cloud coverage",0,1,&WeatherState::_cloud_coverage);
            Field("Cloud weight",0,1,&WeatherState::_cloud_override_weight);
            Field("Fog density",0,1,&WeatherState::_fog_density);
            Field("Fog weight",0,1,&WeatherState::_fog_override_weight);
            for (u32 axis=0;axis<3;++axis)
            {
                const char *label=axis==0?"Wind direction X":axis==1?"Wind direction Y":"Wind direction Z";
                auto *slider=AddFloatSliderRow(_layout,label,-1,1,0,[this,axis](f32 v){
                    if(axis==0)_draft._wind_direction.x=v;
                    else if(axis==1)_draft._wind_direction.y=v;
                    else _draft._wind_direction.z=v;
                    ApplyManual();
                });
                CompactRow(slider);
                _sliders.push_back({slider,[this,axis]{return axis==0?_draft._wind_direction.x:axis==1?_draft._wind_direction.y:_draft._wind_direction.z;}});
            }
            Field("Wind speed m/s",0,40,&WeatherState::_wind_speed);
            Field("Gust strength",0,10,&WeatherState::_wind_gust_strength);
            Field("Wind weight",0,1,&WeatherState::_wind_override_weight);
            Button("Runtime values","Capture current",[this]{if(auto *c=Controller()){_draft=c->State();RefreshDraft();}});
            AddSectionTitle(_layout,"Save New Preset");
            Scalar("Accumulation rate",0,1,_accumulation_rate);
            Scalar("Melt rate",0,1,_melt_rate);
            _path=AddTextInputRow(_layout,"Project URI","project://NewWeather.alasset",[](const String &){});
            CompactRow(_path);
            Button("New asset","Save new preset",[this]{SavePreset();});
            AddSectionTitle(_layout,"Resolved State");
            _status=_layout->AddChild<EditorText>("Runtime editing does not dirty the Scene.");
            _status->SetAutoWrap(true);
            _status->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            _readout=_layout->AddChild<EditorText>("No active Scene.");
            _readout->SetAutoWrap(true);
            _readout->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
        }
        void Update()
        {
            auto *scene=ActiveScene();
            if (!scene) { _scene_runtime_id=0;_readout->SetText("No active Scene.",false);return; }
            if(_scene_runtime_id!=scene->ID())
            {
                _scene_runtime_id=scene->ID();
                auto &ctrl=scene->GetWeatherController();
                _draft=ctrl.State();RefreshDraft();
                _pause->SetChecked(ctrl.Paused(),false);
                _lock->SetChecked(ctrl.AccumulationLocked(),false);
            }
            const auto &w=scene->GetWeatherSnapshot();
            const auto &state=scene->GetWeatherController().State();
            _readout->SetText(std::format("Active: {} | Cloud {:.2f} | Fog {:.2f} | Wind {:.2f}\nPrecipitation {:.2f} | Snow fraction {:.2f} | Accumulation {:.2f}\nTemperature {:.1f} C | Humidity {:.2f}\nSnow density {:.2f} particles/m3 | Size {:.1f} mm | Fall {:.2f} m/s",
                w._active,w._cloud_weight,w._fog_weight,w._wind_weight,w._precipitation_rate,w._snow_fraction,w._snow_accumulation,
                state._temperature,state._humidity,
                Snowfall::NominalParticlesPerCubicMeter(Snowfall::DensityLayers(w._precipitation_rate,w._snow_fraction,w._snow_particle_density_multiplier)),
                w._snow_particle_size_m*1000.0f,w._snow_fall_speed_mps),false);
        }
    };
    WeatherEditor::WeatherEditor() : DockWindow("Weather",{420.0f,720.0f}),_impl(MakeScope<Impl>())
    {
        _content_root->AddChild(_impl->_root);
        _impl->_root->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill,ESizePolicy::kFill);
    }
    WeatherEditor::~WeatherEditor() = default;
    void WeatherEditor::Update(f32 dt)
    {
        DockWindow::Update(dt);
        if (_content_widget && _content_widget->_visibility == EVisibility::kVisible) _impl->Update();
    }
}

