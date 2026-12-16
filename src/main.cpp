#include "ConsoleHook.h"
#include "Jump.h"

namespace
{
	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (a_msg->type == SKSE::MessagingInterface::kPostPostLoad) {
			ConsoleHook::Install();  // after Console Command Extender (kPostLoad), so this runs first
		} else if (a_msg->type == SKSE::MessagingInterface::kDataLoaded) {
			Jump::OnDataLoaded();
		} else if (a_msg->type == SKSE::MessagingInterface::kPreLoadGame || a_msg->type == SKSE::MessagingInterface::kNewGame) {
			Jump::OnGameChange();  // a jump under way must not outlive the game it started in (god mode would leak)
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	// CommonLib opens Documents\My Games\Skyrim Special Edition\SKSE\SKQEBetterCOC.log itself.
	SKSE::Init(a_skse);
	SKSE::log::info("SKQEBetterCOC v" PLUGIN_VERSION_STRING " loaded, game version {}", REL::Module::get().version().string());
	Jump::Install();

	if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
		SKSE::log::critical("Failed to register the SKSE message listener");
		return false;
	}
	return true;
}
