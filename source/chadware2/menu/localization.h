#pragma once

enum class Language { EN, RU };

inline Language g_Language = Language::EN; // по умолчанию английский

inline void ToggleLanguage() {
    g_Language = (g_Language == Language::RU) ? Language::EN : Language::RU;
}

// Возвращает указатель на статический литерал — краш невозможен
inline const char* Tr(const char* ru, const char* en) {
    return (g_Language == Language::RU) ? ru : en;
}