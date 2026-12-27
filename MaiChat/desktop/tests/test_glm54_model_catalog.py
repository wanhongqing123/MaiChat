"""Keep host model choices and provider routes aligned without contacting providers."""
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]


class Glm54HostCatalogTest(unittest.TestCase):
    def test_desktop_choices_and_routes_replace_only_flagship(self):
        # Both views select from the same catalog. Check the authoritative
        # choices and the binding that renders them, not duplicated literals.
        source = (ROOT / "desktop/src/agent/DesktopAccountModelClient.cpp").read_text(encoding="utf-8")
        self.assertIn('"glm-5.4"', source)
        self.assertIn('"glm-5.3-flash"', source)
        self.assertNotIn('"glm-5.3"', source)
        remote = (ROOT / "desktop/src/agent/RemoteAgentPanel.cpp").read_text(encoding="utf-8")
        self.assertIn("DesktopAccountModelClient::supportedModels()", remote)
        self.assertIn("for (const auto& model : sessionModelChoices())", remote)

    def test_local_creator_uses_the_same_offered_catalog_as_routing(self):
        source = (ROOT / "desktop/src/agent/DesktopMaiAgentConversationSource.cpp").read_text(encoding="utf-8")
        self.assertIn("DesktopAccountModelClient::supportedModels()", source)
        self.assertIn("DesktopAccountModelClient::displayName(model)", source)

    def test_ios_choices_and_provider_keep_flash_and_responses(self):
        source = (ROOT / "ios/MaiChat/MaiChat/Assistant/AIAssistantModel.swift").read_text(encoding="utf-8")
        self.assertIn('"glm-5.4", "glm-5.3-flash"', source)
        self.assertIn('case "glm-5.4": return "GLM-5.4"', source)
        self.assertIn('https://open.bigmodel.cn/api/v1', source)
        view = (ROOT / "ios/MaiChat/MaiChat/Assistant/AIAssistantView.swift").read_text(encoding="utf-8")
        self.assertIn("AIModelSettings.cloudProviders", view)
        self.assertIn("provider?.models ?? []", view)
        self.assertIn(r"ForEach(modelIDs, id: \.self)", view)
        self.assertIn('accessibilityIdentifier("ai-primary-model-" + id)', view)
        self.assertNotIn('ai-primary-model-glm-5.3"', view)

    def test_ios_saved_alias_is_exact_and_read_only(self):
        source = (ROOT / "ios/MaiChat/MaiChat/Assistant/AIAssistantModel.swift").read_text(encoding="utf-8")
        self.assertRegex(source, r'model == "glm-5\.3" \? "glm-5\.4" : model')
        self.assertIn('settings.migrateLegacyCloudSelection()', source)
        self.assertNotRegex(source, r'replacingOccurrences\(of: "glm-5\.3"')

    def test_desktop_restores_preferences_through_shared_core(self):
        source = (ROOT / "desktop/src/agent/AgentController.cpp").read_text(encoding="utf-8")
        self.assertIn('maiCanonicalCloudModel(model.isEmpty()', source)


if __name__ == "__main__":
    unittest.main()
