# Transforme INPUT en tableau C++ dans OUTPUT. Un tableau d'octets contourne la limite de
# taille des chaînes littérales de MSVC.
file(READ "${INPUT}" content HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," content "${content}")
string(REGEX REPLACE "(0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],)" "\\1\n" content "${content}")
file(WRITE "${OUTPUT}" "#include <cstddef>
namespace dragon_eyes {
extern const unsigned char kReportTemplate[];
extern const std::size_t kReportTemplateSize;
const unsigned char kReportTemplate[] = {
${content}};
const std::size_t kReportTemplateSize = sizeof(kReportTemplate);
}
")
