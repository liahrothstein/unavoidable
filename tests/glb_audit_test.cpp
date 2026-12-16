// Этап 1–2 (подготовлено на этапе 0): приёмочный тест аудитора GLB.
// Запускает tools/audit_glb.py на фикстурах:
//   * минимальный валидный GLB -> аудит проходит;
//   * GLB с bufferView за границей buffer -> аудит обязан провалиться.
// Ассеты реального Godot-наследия приедут в assets/models/ отдельной
// передачей (121 МБ), и этот же auditor будет прогнан уже на них.
//
// Кросс-платформенно (Linux + Windows): никакой shell-логистики —
// фикстуры копируем через std::filesystem, аудитора запускаем через
// _popen/popen c "python audit_glb.py <dir>" (сам скрипт переносим:
// только json/struct/pathlib).

#include <cstdio>
#include <cstdlib>
#include <string>

#include <filesystem>

namespace {

namespace fs = std::filesystem;

#ifdef _WIN32
FILE* popen_raw(const char* cmd) { return _popen(cmd, "r"); }
int pclose_raw(FILE* p) { return _pclose(p); }
const char* kPython = "python";   // Windows: py -3 или python в PATH
#else
FILE* popen_raw(const char* cmd) { return popen(cmd, "r"); }
int pclose_raw(FILE* p) { return pclose(p); }
const char* kPython = "python3";
#endif

std::string run_command(const std::string& cmd) {
    // popen достаточно: вывод аудитора короткий, читаем построчно.
    std::string out;
    FILE* pipe = popen_raw(cmd.c_str());
    if (pipe == nullptr) return "popen failed";
    char buf[512];
    while (fgets(buf, sizeof(buf), pipe) != nullptr) {
        out += buf;
    }
    pclose_raw(pipe);
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <repo_root> <auditor_path>\n", argv[0]);
        return 2;
    }
    const fs::path root = fs::path(argv[1]);
    const fs::path auditor = fs::path(argv[2]);

    // Собираем временный каталог с двумя моделями и пустым манифестом.
    // Никаких rm/mkdir через shell — только std::filesystem.
    std::error_code ec;
    const fs::path tmp = root / "tests" / "fixtures" / "audit_run";
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "models", ec);
    if (ec) {
        std::fprintf(stderr, "fixture prep failed: %s\n", ec.message().c_str());
        return 2;
    }
    fs::copy_file(root / "tests/fixtures/minimal_triangle.glb",
                  tmp / "models/minimal_triangle.glb", fs::copy_options::overwrite_existing, ec);
    fs::copy_file(root / "tests/fixtures/minimal_triangle_broken.glb",
                  tmp / "models/minimal_triangle_broken.glb",
                  fs::copy_options::overwrite_existing, ec);
    if (ec) {
        std::fprintf(stderr, "fixture copy failed: %s\n", ec.message().c_str());
        return 2;
    }
    // Пустой манифест: аудитор сканирует models/, манифест — только признак корня.
    FILE* mf = std::fopen((tmp / "manifest.json").string().c_str(), "wb");
    if (mf == nullptr) {
        std::fprintf(stderr, "manifest write failed\n");
        return 2;
    }
    std::fputs("{\"models\":[]}", mf);
    std::fclose(mf);

    // Аудит: python audit_glb.py <dir>. Путь в кавычках — пробелы в пути
    // Windows-машин (D:\Development\...) не должны ломать команду.
    const std::string audit_cmd = std::string(kPython) + " \"" +
                                  auditor.string() + "\" \"" + tmp.string() + "\" 2>&1";
    const std::string out = run_command(audit_cmd);
    std::fputs(out.c_str(), stdout);

    // Ожидание: валидная OK, битая FAIL -> аудитор выходит с кодом 1,
    // и в выводе есть обе строки статуса.
    const bool valid_ok = out.find("minimal_triangle.glb") != std::string::npos &&
                          out.find("OK") != std::string::npos;
    const bool broken_failed = out.find("minimal_triangle_broken.glb") != std::string::npos &&
                               out.find("FAIL") != std::string::npos;
    const bool summary_1_of_2 = out.find("1/2 OK") != std::string::npos;

    if (!valid_ok || !broken_failed || !summary_1_of_2) {
        std::fprintf(stderr, "glb_audit_test: FAIL (auditor misbehaved on fixtures)\n");
        return 1;
    }
    std::printf("glb_audit_test: PASS\n");
    return 0;
}
