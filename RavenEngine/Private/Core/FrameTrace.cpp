#include "Core/FrameTrace.hpp"

#include "Core/ReloadService.hpp"
#include "Raven/Core/GameModule.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/PathText.hpp"

#include <fstream>
#include <iomanip>
#include <ostream>
#include <stdexcept>
#include <string>

namespace Raven
{
	namespace
	{
		thread_local FrameMetrics* CurrentMetrics = nullptr;

		// One frame trace column: its header and how a sample writes its value.
		struct TraceColumn
		{
			const char* Name;
			void (*Write)(std::ostream& out, const FrameSample& sample);
		};

		template<auto Field>
		void WriteMetric(std::ostream& out, const FrameSample& sample)
		{
			out << sample.Metrics.*Field;
		}

		// The frame trace's columns in order; scripts/Benchmark3D.py reads them by name. The GPU pass slots
		// follow, one column each.
		constexpr TraceColumn TraceColumns[]{
			{ "start_ns", WriteMetric<&FrameMetrics::Start> },
			{ "work_ns", [](std::ostream& out, const FrameSample& sample) { out << sample.Work; } },
			{ "drawable", [](std::ostream& out, const FrameSample& sample) { out << sample.Drawable; } },
			{ "gameplay_ns", WriteMetric<&FrameMetrics::Gameplay> },
			{ "scene_gather_ns", WriteMetric<&FrameMetrics::SceneGather> },
			{ "world_ns", WriteMetric<&FrameMetrics::WorldTransforms> },
			{ "render_prepare_ns", WriteMetric<&FrameMetrics::RenderPrepare> },
			{ "record_submit_ns", WriteMetric<&FrameMetrics::RecordSubmit> },
			{ "fence_wait_ns", WriteMetric<&FrameMetrics::FenceWait> },
			{ "acquire_wait_ns", WriteMetric<&FrameMetrics::AcquireWait> },
			{ "present_wait_ns", WriteMetric<&FrameMetrics::PresentWait> },
			{ "presented_ns", WriteMetric<&FrameMetrics::Presented> },
			{ "gpu_frame_ns", WriteMetric<&FrameMetrics::GpuFrame> },
			{ "gpu_ns", WriteMetric<&FrameMetrics::Gpu> },
			{ "gpu_cull_ns", WriteMetric<&FrameMetrics::GpuCull> },
			{ "visible_meshes", WriteMetric<&FrameMetrics::VisibleMeshes> },
			{ "draw_calls", WriteMetric<&FrameMetrics::DrawCalls> },
			{ "game_generation", WriteMetric<&FrameMetrics::GameGeneration> },
			{ "delta_seconds", WriteMetric<&FrameMetrics::DeltaSeconds> },
			{ "benchmark_phase", WriteMetric<&FrameMetrics::BenchmarkPhase> },
			{ "scene_replaced", WriteMetric<&FrameMetrics::SceneReplaced> },
			{ "physics_ns", WriteMetric<&FrameMetrics::Physics> },
			{ "physics_bodies", WriteMetric<&FrameMetrics::PhysicsBodies> },
			{ "physics_active", WriteMetric<&FrameMetrics::PhysicsActive> },
			{ "physics_contacts", WriteMetric<&FrameMetrics::PhysicsContacts> },
			{ "ui_ns", WriteMetric<&FrameMetrics::Ui> },
			{ "ui_quads", WriteMetric<&FrameMetrics::UiQuads> },
			{ "sprites", WriteMetric<&FrameMetrics::Sprites> },
			{ "upload_gpu_ns", WriteMetric<&FrameMetrics::UploadGpu> },
			{ "gpu_memory_bytes", WriteMetric<&FrameMetrics::GpuMemory> },
			{ "record_upload_ns", WriteMetric<&FrameMetrics::RecordUpload> },
			{ "editor_ui_ns", WriteMetric<&FrameMetrics::EditorUi> },
			{ "animation_ns", WriteMetric<&FrameMetrics::Animation> },
			{ "animation_step_ns", WriteMetric<&FrameMetrics::AnimationStep> },
			{ "jobs_ns", WriteMetric<&FrameMetrics::Jobs> },
			{ "render_width", WriteMetric<&FrameMetrics::RenderWidth> },
			{ "render_height", WriteMetric<&FrameMetrics::RenderHeight> },
		};

		std::string Quote(const std::string& text)
		{
			std::string quoted = "\"";
			for (const char value : text)
				quoted += value == '"' ? std::string("\"\"") : std::string(1, value);
			return quoted + '"';
		}

		const char* PhaseName(SystemPhase phase) noexcept
		{
			return phase == SystemPhase::FixedUpdate ? "fixed" : phase == SystemPhase::Control ? "control" : "update";
		}
	}

	FrameMetrics* GetFrameMetrics() noexcept { return CurrentMetrics; }

	ActiveFrameMetrics::ActiveFrameMetrics(bool capture, TraceClock::time_point start)
	{
		if (capture)
		{
			Metrics.emplace().Start = TraceNanoseconds(start.time_since_epoch());
			CurrentMetrics = &*Metrics;
		}
	}

	ActiveFrameMetrics::~ActiveFrameMetrics() { CurrentMetrics = nullptr; }

	void WriteFrameTrace(const std::filesystem::path& path, std::span<const FrameSample> samples)
	{
		std::ofstream trace(path);
		for (std::size_t column = 0; column < std::size(TraceColumns); ++column)
			trace << (column == 0 ? "" : ",") << TraceColumns[column].Name;
		// One column per render-graph pass slot, in the order the renderer logged at startup.
		for (std::size_t pass = 0; pass < MaxTimedPasses; ++pass)
			trace << ",gpu_pass_" << pass << "_ns";
		trace << '\n' << std::setprecision(10);
		for (const auto& sample : samples)
		{
			for (std::size_t column = 0; column < std::size(TraceColumns); ++column)
			{
				if (column != 0)
					trace << ',';
				TraceColumns[column].Write(trace, sample);
			}
			for (const double pass : sample.Metrics.GpuPasses)
				trace << ',' << pass;
			trace << '\n';
		}
		trace.close();
		if (!trace)
			throw std::runtime_error("Cannot write frame timing capture");
	}

	void WriteSystemTrace(const std::filesystem::path& path, std::span<const GameSystemStats> systems)
	{
		std::ofstream out(path);
		out << "system,phase,calls,total_ns,mean_ns,suspended\n";
		for (const auto& stats : systems)
			out << stats.Name << ',' << PhaseName(stats.Phase) << ',' << stats.Calls << ',' << stats.Nanoseconds << ','
				<< (stats.Calls ? stats.Nanoseconds / stats.Calls : 0) << ',' << stats.Suspended << '\n';
		out.close();
		if (!out)
			throw std::runtime_error("Cannot write system timing capture");
	}

	void WriteReloadTrace(const std::filesystem::path& path)
	{
		std::ofstream reloads(path);
		reloads << "name,importer_version,inputs,imports,failures,superseded,last_import_ms,last_publish_ms,trigger,output,last_error\n";
		for (const auto& record : ReloadService::GetRecords())
		{
			std::string trigger;
			for (const auto& input : record.Trigger)
				trigger += (trigger.empty() ? "" : ";") + PathToUtf8(input.filename());
			reloads << Quote(record.Name) << ',' << record.ImporterVersion << ',' << record.Inputs.size() << ','
				<< record.Imports << ',' << record.Failures << ',' << record.Superseded << ','
				<< record.LastImport.count() << ',' << record.LastPublish.count() << ',' << Quote(trigger) << ','
				<< Quote(record.Output) << ',' << Quote(record.LastError) << '\n';
		}
		reloads.close();
		if (!reloads)
			throw std::runtime_error("Cannot write reload record capture");
		Log(LogLevel::Info, "Reload service: " + std::to_string(ReloadService::GetRecords().size()) +
			" watched consumers on " + std::to_string(ReloadService::GetThreadCount()) + " threads");
	}
}
