// The 3D sample game: free flight through the Perspective, Gallery, Assemblies, Puzzle and
// Collection scenes and the benchmark scenes, or the orbit demo with `--orbit`.
//
// This file is the module's entry: the contract, the components, the input mapping and the system
// order. The systems live in one file per object (SampleSystems.hpp).

#include "SampleSystems.hpp"
#include "GameContract.hpp"

#include "Raven/Core/Api.hpp"

// These two C-linkage signatures stay fixed. The host checks the contract before
// registering systems, and keeps them only while this module generation is loaded.
extern "C" RAVEN_GAME_API const char* RavenGetGameContract() noexcept
{
	return Raven::GameBuild::Contract;
}

extern "C" RAVEN_GAME_API void RavenRegisterSystems(Raven::SystemTable& systems)
{
	using namespace Samples;
	systems.Component<SwitchComponent>();
	systems.Component<RotatorComponent>();
	systems.Component<DoorComponent>();
	systems.Component<GoalComponent>();
	systems.Component<PickupComponent>();
	systems.Component<AttemptComponent>();
	systems.Component<OrbitCameraComponent>();
	systems.Component<ControlledMeshComponent>();
	systems.Component<BeaconComponent>();
	systems.Component<DemoComponent>();
	systems.Component<OrderToggleComponent>();
	systems.Component<PatrolComponent>();
	systems.Component<CharacterComponent>();
	systems.Component<BattleComponent>();
	systems.Component<BattleUnitComponent>();
	systems.Component<BattleOrderComponent>();
	systems.Component<BattleSelectionComponent>();
	systems.Component<FogOfWarComponent>();
	systems.Component<VisionComponent>();

	const auto key = [](Key value) { return InputBinding{ InputCode::FromKey(value) }; };
	const InputBinding pause[]{ key(Key::Space) };
	const InputBinding order[]{ key(Key::O), key(Key::F1) };
	const InputBinding swap[]{ key(Key::G) };
	const InputBinding restart[]{ key(Key::R) };
	const InputBinding next[]{ key(Key::Enter) };
	systems.InputContext({ .Name = PlayContext });
	systems.Action({ PlayContext, PauseAction, ActionKind::Button, pause });
	systems.Action({ PlayContext, OrderAction, ActionKind::Button, order });
	systems.Action({ PlayContext, SwapAction, ActionKind::Button, swap });
	systems.Action({ PlayContext, RestartAction, ActionKind::Button, restart });
	systems.Action({ PlayContext, ContinueAction, ActionKind::Button, next });

	const auto axis = [](Key value, float scale) { return InputBinding{ InputCode::FromKey(value), Modifier::None, scale }; };
	const InputBinding walkX[]{ axis(Key::Right, 1.0f), axis(Key::Left, -1.0f) };
	const InputBinding walkY[]{ axis(Key::Up, 1.0f), axis(Key::Down, -1.0f) };
	const InputBinding run[]{ key(Key::RightShift) };
	const InputBinding swing[]{ key(Key::F) };
	const InputBinding dodge[]{ key(Key::C) };
	const InputBinding hit[]{ key(Key::H) };
	systems.InputContext({ .Name = CharacterContext, .Active = false });
	systems.Action({ CharacterContext, CharacterXAction, ActionKind::Axis, walkX });
	systems.Action({ CharacterContext, CharacterYAction, ActionKind::Axis, walkY });
	systems.Action({ CharacterContext, CharacterRunAction, ActionKind::Button, run });
	systems.Action({ CharacterContext, CharacterSwingAction, ActionKind::Button, swing });
	systems.Action({ CharacterContext, CharacterDodgeAction, ActionKind::Button, dodge });
	systems.Action({ CharacterContext, CharacterHitAction, ActionKind::Button, hit });

	systems.Add({ "Patrol", SystemPhase::FixedUpdate, 0, &PatrolSystem });
	systems.Add({ "Characters", SystemPhase::FixedUpdate, 0, &CharacterSystem });
	systems.Add({ "CharacterEvents", SystemPhase::FixedUpdate, 1, &CharacterEventSystem });
	systems.Add({ "CharacterControl", SystemPhase::Control, 0, &CharacterControlSystem });
	systems.Add({ "BattleCommand", SystemPhase::Control, 0, &BattleCommandSystem });
	systems.Add({ "BattleOrders", SystemPhase::FixedUpdate, 1, &BattleOrderSystem });
	systems.Add({ "BattleUnits", SystemPhase::FixedUpdate, 2, &BattleUnitSystem });
	systems.Add({ "BattleFormation", SystemPhase::FixedUpdate, 3, &BattleFormationSystem });
	systems.Add({ "BattleReinforcements", SystemPhase::FixedUpdate, 4, &BattleReinforcementSystem });
	systems.Add({ "BattleSelection", SystemPhase::Update, 5, &BattleSelectionSystem });
	systems.Add({ "FreeFly", SystemPhase::Update, 0, &FreeFlySystem });
	systems.Add({ "OrbitCamera", SystemPhase::Update, 0, &OrbitCameraSystem });
	systems.Add({ "MeshRotation", SystemPhase::Update, 10, &MeshRotationSystem });
	systems.Add({ "Interaction", SystemPhase::Update, 20, &InteractionSystem });
	systems.Add({ "Rotators", SystemPhase::Update, 21, &RotatorSystem });
	systems.Add({ "Doors", SystemPhase::Update, 22, &DoorSystem });
	systems.Add({ "Demo", SystemPhase::Update, 30, &DemoSystem });
	systems.Add({ "FogOfWar", SystemPhase::Update, 40, &FogOfWarSystem });
	systems.Add({ "LightEdits", SystemPhase::Update, 50, &LightEditSystem });
	systems.Add({ "Trace", SystemPhase::Update, 100, &TraceSystem });
}
