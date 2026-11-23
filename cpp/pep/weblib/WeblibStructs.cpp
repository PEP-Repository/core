#include <pep/weblib/WeblibStructs.hpp>
#include <pep/core-client/CoreClient.hpp> // IWYU pragma: keep (for member access on EnumerateResult)

#include <pep/utils/CollectionUtils.hpp>
#include <pep/weblib/EmscriptenMapBinding.hpp>
#include <pep/weblib/EmscriptenVectorBinding.hpp>
#include <pep/utils/TypeTraits.hpp> // for FieldAsConst

#include <boost/algorithm/hex.hpp>
#include <boost/preprocessor/stringize.hpp>
#include <boost/preprocessor/seq/for_each.hpp>
#include <boost/preprocessor/variadic/to_seq.hpp>

#include <emscripten/bind.h>
#include <emscripten/val.h>
#include <emscripten/wire.h> // for emscripten::nonnull

#include <cassert>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>

using namespace emscripten;
using namespace pep;
using namespace pep::weblib;

// Add Embind serialization for weblib structures

#define PEP_FIELD(r, type, member) \
  .field(BOOST_PP_STRINGIZE(member), &type::member)

#define PEP_BINDINGS(type, ...)                  \
  EMSCRIPTEN_BINDINGS(type) {                    \
    value_object<type>(BOOST_PP_STRINGIZE(type)) \
      BOOST_PP_SEQ_FOR_EACH(                     \
        PEP_FIELD,                               \
        type,                                    \
        BOOST_PP_VARIADIC_TO_SEQ(__VA_ARGS__)    \
      );                                         \
  }

EMSCRIPTEN_BINDINGS(optionals) {
  register_optional<decltype(CppInitConfig::logLevel)::value_type>();
  register_optional<decltype(ListQuery::subjectGroups)::value_type>();
  register_optional<decltype(ListQuery::subjects)::value_type>();
  register_optional<decltype(ListQuery::columnGroups)::value_type>();
  register_optional<decltype(ListQuery::columns)::value_type>();
  register_optional<decltype(ListQuery::mode)::value_type>();
  register_optional<decltype(std::declval<CellEntry>().partialMetadataView())::mapped_type::value_type>();
  register_optional<decltype(User::displayId)::value_type>();
  register_optional<decltype(User::primaryId)::value_type>();
  register_optional<decltype(UserGroupMembership::expiration)::value_type>();
  register_optional<decltype(UserGroupInfo::maxAuthValiditySeconds)::value_type>();
  register_optional<decltype(ListColumnsQuery::includeImplicitlyGranted)::value_type>();
  register_optional<decltype(AccessManagerFilter::pointInTime)::value_type>();
  register_optional<decltype(AccessManagerFilter::column)::value_type>();
  register_optional<decltype(AccessManagerFilter::columnGroup)::value_type>();
  register_optional<decltype(AccessManagerFilter::subjectGroup)::value_type>();
  register_optional<decltype(AccessManagerFilter::userGroup)::value_type>();
}

PEP_BINDINGS(CppInitConfig,
  logLevel
)

PEP_BINDINGS(ListColumnsQuery,
  includeImplicitlyGranted,
  requireModes
)

PEP_BINDINGS(ListQuery,
  subjectGroups,
  subjects,
  columnGroups,
  columns,
  mode
)

PEP_BINDINGS(ColumnGroupAccessModes,
  read,
  readMeta,
  write,
  writeMeta
)

PEP_BINDINGS(AccessibleColumnGroup,
  name,
  modes,
  columns
)

PEP_BINDINGS(EnrolledUser,
  userGroup,
  user
)

PEP_BINDINGS(SubjectGroupAccessModes,
  access,
  enumerate
)

PEP_BINDINGS(SubjectGroup,
  name,
  modes
)

PEP_BINDINGS(ParticipantPersonalia,
  firstName,
  middleName,
  lastName,
  dateOfBirth
)

PEP_BINDINGS(StoreQuery,
  subject,
  column,
  reader,
  metadata
)

PEP_BINDINGS(StoreResult,
  id
)

PEP_BINDINGS(UserGroupMembership,
  userGroup,
  expiration
)

PEP_BINDINGS(User,
  displayId,
  primaryId,
  otherUids,
  groups
)

PEP_BINDINGS(UserGroupInfo,
  name,
  maxAuthValiditySeconds
)

PEP_BINDINGS(UserQueryResult,
  users,
  userGroups
)

PEP_BINDINGS(ColumnGroup,
  name,
  columns
)

PEP_BINDINGS(ColumnGroupAccessRuleInfo,
  columnGroup,
  userGroup,
  modes,
  impliedOnlyModes
)

PEP_BINDINGS(SubjectGroupAccessRuleInfo,
  subjectGroup,
  userGroup,
  modes
)

PEP_BINDINGS(AccessManagerFilter,
  pointInTime,
  column,
  columnGroup,
  subjectGroup,
  userGroup
)

PEP_BINDINGS(AccessManagerState,
  columns,
  columnGroups,
  columnGroupAccessRules,
  subjectGroups,
  subjectGroupAccessRules
)

std::unordered_map<std::string, std::optional<val>> CellEntry::partialMetadataView() const {
  using namespace std::ranges;
  return inner->metadata.extra()
    | views::transform([](const auto& entry) {
      const auto& [key, value] = entry;
      std::optional<val> view;
      if (!value.isEncrypted()) {
        std::span plaintext = pep::ConvertBytes<std::uint8_t>(value.plaintext());
        view.emplace(typed_memory_view(plaintext.size(), plaintext.data()));
      }
      return std::pair{key, std::move(view)};
    })
    | to<decltype(partialMetadataView())>();
}

std::string CellEntry::id() const {
  return boost::algorithm::hex(inner->id);
}

std::string CellEntry::subjectLocalPseudonym() const {
  assert(inner->accessGroupPseudonym && "accessGroupPseudonym not set");
  return inner->accessGroupPseudonym->text();
}

std::string CellEntry::subjectEncryptedOriginId() const {
  return inner->localPseudonyms->polymorphic.text();
}

const std::string& CellEntry::column() const { return inner->column; }
double CellEntry::fileSize() const { return static_cast<double>(inner->fileSize); }

CellData::CellData(const CellEntry* entry, val contentReadableStream)
      : entry{entry}, contentReadableStream(std::move(contentReadableStream)) {}

val CellData::content() const {
  return *contentReadableStream;
}


// These classes will remain alive in C++ land, unlike the value_object structs above, which get mapped to plain JS objects
EMSCRIPTEN_BINDINGS(weblibStructs) {
  class_<CellEntry>("CellEntry")
    .property("id", &CellEntry::id)
    .property("subjectLocalPseudonym", &CellEntry::subjectLocalPseudonym)
    .property("subjectEncryptedOriginId", &CellEntry::subjectEncryptedOriginId)
    .property("column", &CellEntry::column)
    .property("fileSize", &CellEntry::fileSize)
    .function("partialMetadataView", &CellEntry::partialMetadataView)
  ;
  class_<CellData>("CellData")
    .property("entry", FieldAsConst(&CellData::entry), return_value_policy::reference(), nonnull<ret_val>())
    .property("content", &CellData::content)
  ;
}
