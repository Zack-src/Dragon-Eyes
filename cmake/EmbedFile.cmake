# Transforme INPUT en tableau C++ nommé NAME (et NAME##Size) dans OUTPUT. Un tableau d'octets contourne la limite de
# taille des chaînes littérales de MSVC.
file(READ "${INPUT}" content HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," content "${content}")
string(REGEX REPLACE "(0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],0x[0-9a-f][0-9a-f],)" "\\1\n" content "${content}")
file(WRITE "${OUTPUT}" "#include <cstddef>
namespace dragon_eyes {
extern const unsigned char ${NAME}[];
extern const std::size_t ${NAME}Size;
const unsigned char ${NAME}[] = {
${content}};
const std::size_t ${NAME}Size = sizeof(${NAME});
}
")
