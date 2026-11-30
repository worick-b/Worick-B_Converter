#include <jni.h>
#include <GLES3/gl3.h>
#include "nanovg.h"
#define NANOVG_GLES3_IMPLEMENTATION
#include "nanovg_gl.h"
#include "ShawarmaUI_Android.h"
#include "ShawarmaIcons.h"

#include <string>
#include <vector>
#include <array>
#include <mutex>
#include <algorithm>

#ifndef FOSS_BUILD
#define FOSS_BUILD 0
#endif

struct PresetItem {
    std::string nome;
    std::string extensao;
    std::string args;
};

struct AppConverterState {
    bool isPtBr = true;
    int temaIdx = 0;            // 0 = Gold, 1 = Red, 2 = Cyber, 3 = Rose, 4 = Ice
    int abaAtual = 0;           // 0 = Converter, 1 = Presets, 2 = Log
    int modoLote = 0;           // 0 = Arquivo Unico, 1 = Pasta (Lote)
    int motorIdx = 0;           // 0 = FFmpeg 8.1, 1 = MKVMerge 57.0
    int presetIdx = 0;

    std::string caminhoSelecionado;
    std::vector<PresetItem> presets;

    std::string editNome;
    std::string editExt;
    std::string editArgs;

    std::mutex mtx;
    bool convertendo = false;
    float progresso = 0.0f;
    std::string statusTexto;
    std::string logSaida;
};

static NVGcontext* g_vg = nullptr;
static ShawarmaUI::Context g_ui;
static AppConverterState g_app;

static JavaVM* g_jvm = nullptr;
static jobject g_activityObj = nullptr;
static jmethodID g_midRequestRender = nullptr;
static jmethodID g_midShowKeyboard = nullptr;
static jmethodID g_midPickPath = nullptr;
static jmethodID g_midStartConvert = nullptr;
static jmethodID g_midCancelConvert = nullptr;
static jmethodID g_midSavePresetsJson = nullptr;
static jmethodID g_midImportPresets = nullptr;
static jmethodID g_midExportPresets = nullptr;
static jmethodID g_midSavePrefs = nullptr;

static void AplicarTemaPorIndice(int idx) {
    g_app.temaIdx = ((idx % 5) + 5) % 5;
    if (g_app.temaIdx == 0) g_ui.ApplyTheme(ShawarmaUI::Theme::TealGold);
    else if (g_app.temaIdx == 1) g_ui.ApplyTheme(ShawarmaUI::Theme::NeonRed);
    else if (g_app.temaIdx == 2) g_ui.ApplyTheme(ShawarmaUI::Theme::CyberPurple);
    else if (g_app.temaIdx == 3) g_ui.ApplyTheme(ShawarmaUI::Theme::RoseGold);
    else g_ui.ApplyTheme(ShawarmaUI::Theme::LightClean);
}

static int g_width = 0;
static int g_height = 0;

static const char* Tr(const char* pt, const char* en) {
    return g_app.isPtBr ? pt : en;
}

static std::string IconLabel(const char* iconUtf8, const char* text) {
    return std::string(iconUtf8) + "  " + text;
}

static std::string EscapeJson(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') continue;
        else if (c == '\t') out += "\\t";
        else out.push_back(c);
    }
    return out;
}

static std::string SerializePresetsToJson(const std::vector<PresetItem>& list) {
    std::string json = "{\n  \"presets\": [\n";
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& p = list.at(i);
        json += "    {\"nome\":\"" + EscapeJson(p.nome) + "\","
                "\"extensao\":\"" + EscapeJson(p.extensao) + "\","
                "\"args\":\"" + EscapeJson(p.args) + "\"}";
        if (i + 1 < list.size()) json += ",";
        json += "\n";
    }
    json += "  ]\n}\n";
    return json;
}

static bool ExtractJsonStringField(const std::string& obj, const std::string& key, std::string& outVal) {
    std::string pat = "\"" + key + "\"";
    size_t kPos = obj.find(pat);
    if (kPos == std::string::npos) return false;
    size_t colon = obj.find(':', kPos + pat.size());
    if (colon == std::string::npos) return false;
    size_t qStart = obj.find('"', colon + 1);
    if (qStart == std::string::npos) return false;

    std::string res;
    bool esc = false;
    for (size_t i = qStart + 1; i < obj.size(); ++i) {
        char c = obj.at(i);
        if (esc) {
            if (c == 'n') res.push_back('\n');
            else if (c == 't') res.push_back('\t');
            else res.push_back(c);
            esc = false;
        } else if (c == '\\') {
            esc = true;
        } else if (c == '"') {
            outVal = res;
            return true;
        } else {
            res.push_back(c);
        }
    }
    return false;
}

static std::vector<PresetItem> ParsePresetsFromJson(const std::string& json) {
    std::vector<PresetItem> parsed;
    size_t pos = 0;
    while (pos < json.size()) {
        size_t objStart = json.find('{', pos);
        if (objStart == std::string::npos) break;
        size_t objEnd = json.find('}', objStart);
        if (objEnd == std::string::npos) break;

        std::string slice = json.substr(objStart, objEnd - objStart + 1);
        PresetItem item;
        if (ExtractJsonStringField(slice, "nome", item.nome) &&
            ExtractJsonStringField(slice, "extensao", item.extensao) &&
            ExtractJsonStringField(slice, "args", item.args) &&
            !item.nome.empty() && !item.extensao.empty()) {
            parsed.push_back(item);
        }
        pos = objEnd + 1;
    }
    return parsed;
}

static void SincronizarCamposPresetSelecionado() {
    if (g_app.presets.empty()) {
        g_app.presetIdx = 0;
        g_app.editNome.clear();
        g_app.editExt.clear();
        g_app.editArgs.clear();
        return;
    }
    g_app.presetIdx = std::clamp(g_app.presetIdx, 0, static_cast<int>(g_app.presets.size()) - 1);
    const auto& sel = g_app.presets.at(g_app.presetIdx);
    g_app.editNome = sel.nome;
    g_app.editExt  = sel.extensao;
    g_app.editArgs = sel.args;
}

static void RestaurarPresetsPadrao() {
#if FOSS_BUILD
    g_app.presets = {
        { "Audio MP3 (128k)", ".mp3", "-vn -c:a libmp3lame -b:a 128k -ar 44100" },
        { "Audio Opus (96k)", ".opus", "-vn -c:a libopus -b:a 96k -vbr on" },
        { "Video MP4 H.264 (CRF 23)", ".mp4", "-c:v libx264 -preset fast -crf 23 -pix_fmt yuv420p -c:a aac -b:a 128k" },
        { "Video WebM VP9 (CRF 32)", ".webm", "-c:v libvpx-vp9 -crf 32 -b:v 0 -row-mt 1 -c:a libopus -b:a 32k" }
    };
#else
    g_app.presets = {
        { "Audio MP3 (128k)", ".mp3", "-vn -c:a libmp3lame -b:a 128k -ar 44100" },
        { "Audio HE-AAC v2 (39k)", ".aac", "-vn -c:a libfdk_aac -profile:a aac_he_v2 -ac 2 -b:a 39k -ar 44100" },
        { "Audio Opus (96k)", ".opus", "-vn -c:a libopus -b:a 96k -vbr on" },
        { "Video MP4 OpenH264 (2500k)", ".mp4", "-c:v libopenh264 -b:v 2500k -pix_fmt yuv420p -c:a libfdk_aac -b:a 128k" },
        { "Video WebM VP9 (CRF 32)", ".webm", "-c:v libvpx-vp9 -crf 32 -b:v 0 -row-mt 1 -c:a libopus -b:a 96k" }
    };
#endif
    g_app.presetIdx = 0;
    SincronizarCamposPresetSelecionado();
}

static void CallVoidJNI(jmethodID mid) {
    if (!g_jvm || !g_activityObj || !mid) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (g_jvm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        attached = true;
    }
    env->CallVoidMethod(g_activityObj, mid);
    if (attached) g_jvm->DetachCurrentThread();
}

static void CallBoolJNI(jmethodID mid, bool val) {
    if (!g_jvm || !g_activityObj || !mid) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (g_jvm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        attached = true;
    }
    env->CallVoidMethod(g_activityObj, mid, static_cast<jboolean>(val));
    if (attached) g_jvm->DetachCurrentThread();
}

static void CallStringJNI(jmethodID mid, const std::string& str) {
    if (!g_jvm || !g_activityObj || !mid) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (g_jvm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        attached = true;
    }
    jstring jStr = env->NewStringUTF(str.c_str());
    env->CallVoidMethod(g_activityObj, mid, jStr);
    env->DeleteLocalRef(jStr);
    if (attached) g_jvm->DetachCurrentThread();
}

static void SalvarPresetsAutomatico() {
    CallStringJNI(g_midSavePresetsJson, SerializePresetsToJson(g_app.presets));
}

static void DispararConversaoJNI() {
    if (!g_jvm || !g_activityObj || !g_midStartConvert) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (g_jvm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        attached = true;
    }

    std::string ext = ".mkv";
    std::string args = "";
    if (g_app.motorIdx == 0 && !g_app.presets.empty()) {
        const auto& p = g_app.presets.at(g_app.presetIdx);
        ext = p.extensao;
        args = p.args;
    }

    jstring jPath = env->NewStringUTF(g_app.caminhoSelecionado.c_str());
    jstring jExt  = env->NewStringUTF(ext.c_str());
    jstring jArgs = env->NewStringUTF(args.c_str());

    env->CallVoidMethod(g_activityObj, g_midStartConvert,
                        static_cast<jint>(g_app.modoLote),
                        static_cast<jint>(g_app.motorIdx),
                        jPath, jExt, jArgs);

    env->DeleteLocalRef(jPath);
    env->DeleteLocalRef(jExt);
    env->DeleteLocalRef(jArgs);
    if (attached) g_jvm->DetachCurrentThread();
}

static void RenderWorickBUI() {
    bool isConverting = false;
    float progress = 0.0f;
    std::string statusCopy;
    std::string logCopy;
    {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        isConverting = g_app.convertendo;
        progress = g_app.progresso;
        statusCopy = g_app.statusTexto;
        logCopy = g_app.logSaida;
    }

    bool isLandscape = g_ui.GetClientWidth() > g_ui.GetClientHeight();
    int logicalH = g_ui.GetLogicalHeight();

    ShawarmaUI::Color accentCol      = g_ui.style.accent;
    ShawarmaUI::Color greenOk        = g_ui.style.success;
    ShawarmaUI::Color redDanger(196, 54, 44);
    ShawarmaUI::Color redDangerHover(222, 68, 56);
    ShawarmaUI::Color neutralBtn     = g_ui.style.secondaryBtn;
    ShawarmaUI::Color neutralHover   = g_ui.style.secondaryBtnHover;

#if FOSS_BUILD
    g_ui.AlignText().Text("Worick B. Converter FOSS", true);
#else
    g_ui.AlignText().Text("Worick B. Converter", true);
#endif

    constexpr std::array<const char*, 5> kThemeNames = { "Gold", "Red", "Cyber", "Rose", "Ice" };
    g_ui.SameLineRight(136);
    if (g_ui.Button(kThemeNames.at(g_app.temaIdx), 66, 30, neutralBtn, neutralHover)) {
        AplicarTemaPorIndice(g_app.temaIdx + 1);
        if (g_jvm && g_activityObj && g_midSavePrefs) {
            JNIEnv* env = nullptr;
            if (g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) {
                env->CallVoidMethod(g_activityObj, g_midSavePrefs,
                                    static_cast<jboolean>(g_app.isPtBr),
                                    static_cast<jint>(g_app.temaIdx));
            }
        }
        g_ui.Toast(std::string(Tr("Tema: ", "Theme: ")) + kThemeNames.at(g_app.temaIdx), g_ui.style.accent);
    }

    g_ui.SameLineRight(64);
    if (g_ui.Button(g_app.isPtBr ? "PT-BR" : "EN", 64, 30, neutralBtn, neutralHover)) {
        g_app.isPtBr = !g_app.isPtBr;
        if (g_jvm && g_activityObj && g_midSavePrefs) {
            JNIEnv* env = nullptr;
            if (g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) {
                env->CallVoidMethod(g_activityObj, g_midSavePrefs,
                                    static_cast<jboolean>(g_app.isPtBr),
                                    static_cast<jint>(g_app.temaIdx));
            }
        }
        g_ui.Toast(g_app.isPtBr ? "Idioma: Portugues (BR)" : "Language: English", accentCol);
    }

    g_ui.Spacing(isLandscape ? 10 : 4);
    g_ui.TabBar(g_app.abaAtual, {
        Tr("Converter", "Convert"),
        "Presets",
        Tr("Log", "Log")
    });
    g_ui.Spacing(4);

    if (g_app.abaAtual == 0) {
        if (isLandscape) g_ui.Columns(2);
        {
            auto dis = g_ui.Disabled(isConverting);
            if (auto p1 = g_ui.Panel(Tr("Origem & Motor", "Source & Engine"), accentCol)) {
                if (g_ui.SegmentedControl(g_app.modoLote, {
                    IconLabel(ShawarmaIcons::File, Tr("Arquivo", "File")),
                    IconLabel(ShawarmaIcons::Folder, Tr("Pasta (Lote)", "Batch Folder"))
                })) {
                    g_app.caminhoSelecionado.clear();
                }
                g_ui.Spacing(2);
                g_ui.InputTextReadOnly(
                    g_app.caminhoSelecionado.empty()
                        ? Tr("Nenhum arquivo ou pasta selecionado", "No file or folder selected")
                        : g_app.caminhoSelecionado
                );
                std::string pickLbl = g_app.modoLote == 0
                    ? IconLabel(ShawarmaIcons::File, Tr("Selecionar Arquivo de Midia", "Select Media File"))
                    : IconLabel(ShawarmaIcons::Folder, Tr("Selecionar Pasta Completa", "Select Media Folder"));
                if (g_ui.Button(pickLbl, -1, 38)) {
                    CallBoolJNI(g_midPickPath, g_app.modoLote == 1);
                }
                g_ui.SeparatorText(Tr("Motor de Processamento", "Processing Engine"), accentCol);
                g_ui.SegmentedControl(g_app.motorIdx, { "FFmpeg", "MKVMerge" });
            }
        }
        if (isLandscape) g_ui.NextColumn();
        {
            auto dis = g_ui.Disabled(isConverting);
            if (auto p2 = g_ui.Panel(Tr("Configuracao de Saida", "Output Settings"), accentCol)) {
                if (g_app.motorIdx == 0) {
                    std::vector<std::string> nomes;
                    nomes.reserve(g_app.presets.size());
                    for (const auto& item : g_app.presets) nomes.push_back(item.nome);
                    if (g_ui.Combo("combo_presets", g_app.presetIdx, nomes)) {
                        SincronizarCamposPresetSelecionado();
                    }
                } else {
                    g_ui.Badge(Tr("Remux para .mkv", "Remux to .mkv"), greenOk);
                }
                g_ui.TextColored(g_ui.style.textDim, Tr("Salvo em: conv_worickb", "Output to: conv_worickb"));
            }
        }
        if (!isConverting) {
            auto disBtn = g_ui.Disabled(g_app.caminhoSelecionado.empty());
            if (g_ui.Button(IconLabel(ShawarmaIcons::Play, Tr("Iniciar Conversao", "Start Conversion")),
                            -1, 44, ShawarmaUI::Color(46, 145, 85), ShawarmaUI::Color(58, 175, 105))) {
                {
                    std::lock_guard<std::mutex> lock(g_app.mtx);
                    g_app.convertendo = true;
                    g_app.progresso = 0.0f;
                    g_app.statusTexto = Tr("Iniciando processo", "Starting process");
                    g_app.logSaida.clear();
                }
                DispararConversaoJNI();
            }
        } else {
            if (auto pProg = g_ui.Panel("", accentCol)) {
                g_ui.Spinner(20);
                g_ui.SameLine().AlignText().Text(statusCopy.empty() ? Tr("Processando", "Processing") : statusCopy, true);
                int pct = static_cast<int>(progress * 100.0f + 0.5f);
                g_ui.ProgressBar(progress, -1, 20, accentCol, std::to_string(pct) + "%");
                if (g_ui.Button(IconLabel(ShawarmaIcons::Square, Tr("Cancelar", "Cancel")),
                                -1, 36, redDanger, redDangerHover)) {
                    CallVoidJNI(g_midCancelConvert);
                }
            }
        }
        if (isLandscape) g_ui.Columns(1);
    }

    else if (g_app.abaAtual == 1) {
        auto desenharBotoesPreset = [&](int btnH, int bakH) {
            int halfW = static_cast<int>((g_ui.GetAvailWidth() / g_ui.dpiScale - g_ui.style.itemSpacingX) / 2);
            if (g_ui.Button(IconLabel(ShawarmaIcons::Save, Tr("Salvar", "Save")), halfW, btnH)) {
                if (!g_app.editNome.empty() && !g_app.editExt.empty()) {
                    if (g_app.editExt.front() != '.') g_app.editExt.insert(g_app.editExt.begin(), '.');
                    bool atualizado = false;
                    for (size_t i = 0; i < g_app.presets.size(); ++i) {
                        if (g_app.presets.at(i).nome == g_app.editNome) {
                            g_app.presets.at(i) = { g_app.editNome, g_app.editExt, g_app.editArgs };
                            g_app.presetIdx = static_cast<int>(i);
                            atualizado = true;
                            break;
                        }
                    }
                    if (!atualizado) {
                        g_app.presets.push_back({ g_app.editNome, g_app.editExt, g_app.editArgs });
                        g_app.presetIdx = static_cast<int>(g_app.presets.size()) - 1;
                    }
                    SalvarPresetsAutomatico();
                    g_ui.Toast(Tr("Preset salvo!", "Preset saved!"), greenOk);
                }
            }
            g_ui.SameLine();
            {
                auto disDel = g_ui.Disabled(g_app.presets.size() <= 1);
                if (g_ui.Button(IconLabel(ShawarmaIcons::Trash2, Tr("Excluir", "Delete")), halfW, btnH, redDanger, redDangerHover)) {
                    if (g_app.presets.size() > 1) {
                        g_app.presets.erase(g_app.presets.begin() + g_app.presetIdx);
                        SincronizarCamposPresetSelecionado();
                        SalvarPresetsAutomatico();
                        g_ui.Toast(Tr("Preset removido.", "Preset deleted."), accentCol);
                    }
                }
            }
            if (!isLandscape) g_ui.SeparatorText(Tr("Backup", "Backup"), accentCol);
            if (g_ui.Button(IconLabel(ShawarmaIcons::Download, Tr("Importar JSON", "Import JSON")), halfW, bakH, neutralBtn, neutralHover)) {
                CallVoidJNI(g_midImportPresets);
            }
            g_ui.SameLine();
            if (g_ui.Button(IconLabel(ShawarmaIcons::Upload, Tr("Exportar JSON", "Export JSON")), halfW, bakH, neutralBtn, neutralHover)) {
                CallStringJNI(g_midExportPresets, SerializePresetsToJson(g_app.presets));
            }
            if (g_ui.Button(Tr("Restaurar Presets Padrao", "Restore Default Presets"), -1, 34, neutralBtn, neutralHover)) {
                RestaurarPresetsPadrao();
                SalvarPresetsAutomatico();
                g_ui.Toast(Tr("Presets restaurados!", "Defaults restored!"), accentCol);
            }
        };

        std::vector<std::string> nomes;
        for (const auto& item : g_app.presets) nomes.push_back(item.nome);

        if (isLandscape) {
            g_ui.Columns(2);
            if (auto pL = g_ui.Panel(Tr("Editar Preset", "Edit Preset"), accentCol)) {
                if (g_ui.Combo("edit_combo", g_app.presetIdx, nomes)) SincronizarCamposPresetSelecionado();
                g_ui.InputText("p_nome", g_app.editNome, Tr("Nome do Preset", "Preset Name"));
                g_ui.InputText("p_ext", g_app.editExt, Tr("Extensao (ex: .mp3, .mp4)", "Extension (e.g. .mp3, .mp4)"));
            }
            g_ui.NextColumn();
            if (auto pR = g_ui.Panel(Tr("Argumentos & Acoes", "Arguments & Actions"), accentCol)) {
                g_ui.TextColored(g_ui.style.textDim, Tr("Argumentos FFmpeg:", "FFmpeg Arguments:"));
                g_ui.InputTextMultiline("p_args", g_app.editArgs, -1, 75);
                desenharBotoesPreset(36, 34);
            }
            g_ui.Columns(1);
        } else {
            if (auto p = g_ui.Panel(Tr("Gerenciar Presets", "Manage Presets"), accentCol)) {
                if (g_ui.Combo("edit_combo", g_app.presetIdx, nomes)) SincronizarCamposPresetSelecionado();
                g_ui.InputText("p_nome", g_app.editNome, Tr("Nome do Preset", "Preset Name"));
                g_ui.InputText("p_ext", g_app.editExt, Tr("Extensao (ex: .mp3, .mp4)", "Extension (e.g. .mp3, .mp4)"));
                g_ui.TextColored(g_ui.style.textDim, Tr("Argumentos FFmpeg:", "FFmpeg Arguments:"));
                g_ui.InputTextMultiline("p_args", g_app.editArgs, -1, 105);
                desenharBotoesPreset(38, 36);
            }
        }
    } else if (g_app.abaAtual == 2) {
        if (auto p = g_ui.Panel(Tr("Console", "Console"), accentCol)) {
            std::string viewLog = logCopy.empty() ? Tr("Nenhuma saida registrada ainda.", "No output logged yet.") : logCopy;
            int logH = std::max(110, logicalH - 220);
            g_ui.InputTextMultiline("console_log", viewLog, -1, logH, true);
            if (g_ui.Button(IconLabel(ShawarmaIcons::Trash2, Tr("Limpar Log", "Clear Log")), -1, 36, neutralBtn, neutralHover)) {
                std::lock_guard<std::mutex> lock(g_app.mtx);
                g_app.logSaida.clear();
            }
        }
    }
}

extern "C" {

JNIEXPORT void JNICALL
Java_com_worickb_converter_MainActivity_nativeInit(JNIEnv* env, jobject thiz, jfloat density, jboolean isPtBr, jint savedTheme) {
    env->GetJavaVM(&g_jvm);
    if (g_activityObj) env->DeleteGlobalRef(g_activityObj);
    g_activityObj = env->NewGlobalRef(thiz);

    jclass cls = env->GetObjectClass(thiz);
    g_midRequestRender   = env->GetMethodID(cls, "requestRenderFromNative", "()V");
    g_midShowKeyboard    = env->GetMethodID(cls, "setKeyboardVisible", "(Z)V");
    g_midPickPath        = env->GetMethodID(cls, "pickMediaFromNative", "(Z)V");
    g_midStartConvert    = env->GetMethodID(cls, "startConvertFromNative", "(IILjava/lang/String;Ljava/lang/String;Ljava/lang/String;)V");
    g_midCancelConvert   = env->GetMethodID(cls, "cancelConvertFromNative", "()V");
    g_midSavePresetsJson = env->GetMethodID(cls, "savePresetsJsonFromNative", "(Ljava/lang/String;)V");
    g_midImportPresets   = env->GetMethodID(cls, "importPresetsFromNative", "()V");
    g_midExportPresets   = env->GetMethodID(cls, "exportPresetsFromNative", "(Ljava/lang/String;)V");
    g_midSavePrefs       = env->GetMethodID(cls, "savePrefsFromNative", "(ZI)V");

    if (g_vg) { nvgDeleteGLES3(g_vg); g_vg = nullptr; }
    g_vg = nvgCreateGLES3(NVG_ANTIALIAS | NVG_STENCIL_STROKES);
    g_ui.InitGLES3(g_vg, density);
    g_ui.LoadIconFontFromMemory(ShawarmaUI::kIconFontTTF.data(), static_cast<int>(ShawarmaUI::kIconFontTTF.size()));
    AplicarTemaPorIndice(savedTheme);

    g_app.isPtBr = (isPtBr == JNI_TRUE);
    if (g_app.presets.empty()) RestaurarPresetsPadrao();

    g_ui.onRequestRedraw = []() { CallVoidJNI(g_midRequestRender); };
    g_ui.onShowKeyboard  = [](bool show) { CallBoolJNI(g_midShowKeyboard, show); };
}

JNIEXPORT void JNICALL
Java_com_worickb_converter_MainActivity_nativeResize(JNIEnv*, jobject, jint w, jint h, jint topInset, jint bottomInset) {
    g_width = w; g_height = h;
    g_ui.SetSafeAreaInsets(topInset, bottomInset);
}

JNIEXPORT jboolean JNICALL
Java_com_worickb_converter_MainActivity_nativeRender(JNIEnv*, jobject) {
    if (g_width <= 0 || g_height <= 0) return JNI_FALSE;
    g_ui.BeginFrame(g_width, g_height);
    RenderWorickBUI();
    g_ui.EndFrame();
    return g_ui.HasActiveAnimations() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_worickb_converter_MainActivity_nativeTouch(JNIEnv*, jobject, jint action, jint x, jint y) {
    if (action == 0) g_ui.OnTouchDown(x, y);
    else if (action == 1) g_ui.OnTouchUp(x, y);
    else if (action == 2) g_ui.OnTouchMove(x, y);
}

JNIEXPORT void JNICALL
Java_com_worickb_converter_MainActivity_nativeTextCommit(JNIEnv* env, jobject, jstring text) {
    const char* utf = env->GetStringUTFChars(text, nullptr);
    if (utf) { g_ui.OnTextCommit(utf); env->ReleaseStringUTFChars(text, utf); }
}

JNIEXPORT void JNICALL
Java_com_worickb_converter_MainActivity_nativeKeySpecial(JNIEnv*, jobject, jint code) {
    if (code == 1) g_ui.OnKeyBackspace();
    else if (code == 2) g_ui.OnKeyEnter();
}

JNIEXPORT void JNICALL
Java_com_worickb_converter_MainActivity_nativeLoadPresetsJson(JNIEnv* env, jobject, jstring jsonStr, jboolean showToast) {
    if (!jsonStr) return;
    const char* utf = env->GetStringUTFChars(jsonStr, nullptr);
    if (!utf) return;
    std::string raw(utf);
    env->ReleaseStringUTFChars(jsonStr, utf);
    auto loaded = ParsePresetsFromJson(raw);
    if (!loaded.empty()) {
        g_app.presets = std::move(loaded); g_app.presetIdx = 0;
        SincronizarCamposPresetSelecionado();
        if (showToast == JNI_TRUE) {
            SalvarPresetsAutomatico();
            g_ui.Toast(Tr("Presets importados!", "Presets imported!"), g_ui.style.success);
        }
        g_ui.RequestRedraw();
    } else if (showToast == JNI_TRUE) {
        g_ui.Toast(Tr("JSON invalido ou vazio.", "Invalid or empty JSON."), ShawarmaUI::Color(222, 68, 56));
    }
}

JNIEXPORT void JNICALL
Java_com_worickb_converter_MainActivity_nativeNotifyToast(JNIEnv* env, jobject, jstring msg, jboolean isError) {
    if (!msg) return;
    const char* utf = env->GetStringUTFChars(msg, nullptr);
    if (!utf) return;
    std::string text(utf); env->ReleaseStringUTFChars(msg, utf);
    g_ui.Toast(text, isError == JNI_TRUE ? ShawarmaUI::Color(222, 68, 56) : g_ui.style.success);
}

JNIEXPORT void JNICALL
Java_com_worickb_converter_MainActivity_nativeSetSelectedPath(JNIEnv* env, jobject, jstring path) {
    const char* utf = env->GetStringUTFChars(path, nullptr);
    if (utf) { g_app.caminhoSelecionado = utf; env->ReleaseStringUTFChars(path, utf); g_ui.RequestRedraw(); }
}

JNIEXPORT void JNICALL
Java_com_worickb_converter_MainActivity_nativeUpdateProgress(JNIEnv* env, jobject, jfloat prog, jstring status, jstring logAppend) {
    std::lock_guard<std::mutex> lock(g_app.mtx);
    g_app.progresso = prog;
    if (status) { const char* st = env->GetStringUTFChars(status, nullptr); if (st) { g_app.statusTexto = st; env->ReleaseStringUTFChars(status, st); } }
    if (logAppend) { const char* lg = env->GetStringUTFChars(logAppend, nullptr); if (lg) { g_app.logSaida += lg; env->ReleaseStringUTFChars(logAppend, lg); } }
    g_ui.RequestRedraw();
}

JNIEXPORT void JNICALL
Java_com_worickb_converter_MainActivity_nativeOnConvertFinished(JNIEnv*, jobject, jboolean success, jint totalConverted) {
    { std::lock_guard<std::mutex> lock(g_app.mtx); g_app.convertendo = false; g_app.progresso = success ? 1.0f : 0.0f; }
    if (success) {
        std::string msg = g_app.isPtBr ? ("Concluido! " + std::to_string(totalConverted) + " arquivos") : ("Done! " + std::to_string(totalConverted) + " files");
        g_ui.Toast(msg, g_ui.style.success, 3500);
    } else {
        g_ui.Toast(Tr("Conversao interrompida ou falhou.", "Conversion canceled or failed."), ShawarmaUI::Color(222, 68, 56), 3500);
    }
    g_ui.RequestRedraw();
}
} // extern "C"
