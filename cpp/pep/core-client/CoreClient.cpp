#include <pep/async/RxCache.hpp>
#include <pep/async/RxIterate.hpp>
#include <pep/async/RxRequireCount.hpp>
#include <pep/core-client/CoreClient.hpp>
#include <pep/morphing/MorphingPropertySerializers.hpp>
#include <pep/key-components/KeyComponentSerializers.hpp>
#include <pep/networking/EndPoint.PropertySerializer.hpp>
#include <pep/rsk/RskSerializers.hpp>
#include <pep/structure/GlobalConfiguration.hpp>
#include <pep/utils/Compare.hpp>
#include <pep/utils/Configuration.hpp>
#include <pep/utils/File.hpp>
#include <pep/utils/Log.hpp>
#include <pep/utils/MapUtils.hpp>
#include <pep/accessmanager/AccessManagerMessages.hpp> // for ParticipantGroupAccess, IndexedTicket2
#include <pep/accessmanager/AccessManagerProxy.hpp>
#include <pep/async/FakeVoid.hpp>
#include <pep/async/WorkerPool.hpp>
#include <pep/auth/Signed.hpp> // for MessageSigner
#include <pep/crypto/X509Certificate.hpp> // for X509RootCertificates
#include <pep/elgamal/ElgamalEncryption.hpp> // for ElgamalPrivateKey
#include <pep/morphing/EnrolledPartyKeys.hpp>
#include <pep/rsk-pep/Pseudonyms.hpp>
#include <pep/server/ServerProxy.hpp>
#include <pep/storagefacility/StorageFacilityProxy.hpp>
#include <pep/structure/StudyContext.hpp>
#include <pep/ticketing/ColumnAccessModes.hpp>
#include <pep/ticketing/SubjectAccessModes.hpp>
#include <pep/ticketing/TicketingMessages.hpp> // for LocalPseudonyms
#include <pep/transcryptor/TranscryptorProxy.hpp>
#include <pep/utils/EnumUtils.hpp> // for HasFlags
#include <pep/utils/Shared.hpp>

#include <ranges>
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <boost/algorithm/string/predicate.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/asio/io_context.hpp>

#include <rxcpp/operators/rx-concat.hpp>
#include <rxcpp/operators/rx-concat_map.hpp>
#include <rxcpp/operators/rx-flat_map.hpp>
#include <rxcpp/operators/rx-map.hpp>
#include <rxcpp/operators/rx-observe_on.hpp>
#include <rxcpp/operators/rx-reduce.hpp>
#include <rxcpp/operators/rx-merge.hpp>
#include <rxcpp/operators/rx-filter.hpp>
#include <rxcpp/operators/rx-take.hpp>
#include <rxcpp/operators/rx-on_error_resume_next.hpp>
#include <rxcpp/operators/rx-switch_if_empty.hpp>
#include <rxcpp/rx-lite.hpp>

using namespace std::ranges;

namespace pep {

namespace {

const std::string LogTag ("CoreClient");

}

CoreClient::CoreClient(const Builder& builder) :
  MessageSigner(builder.getSigningIdentity()),
  ioContext_(builder.getIoContext()),
  keysFilePath_(builder.getKeysFilePath()),
  caCertFilepath_(builder.getCaCertFilepath()),
  rootCAs_(std::make_shared<X509RootCertificates>(X509CertificatesFromPem(ReadFile(builder.getCaCertFilepath())))),
  privateKeyData_(builder.getPrivateKeyData()),
  privateKeyPseudonyms_(builder.getPrivateKeyPseudonyms()),
  systemPublicKeys_(builder.getSystemPublicKeys()),
  accessManagerEndPoint_(builder.getAccessManagerEndPoint()),
  storageFacilityEndPoint_(builder.getStorageFacilityEndPoint()),
  transcryptorEndPoint_(builder.getTranscryptorEndPoint()) {

  accessManagerProxy_ = tryConnectServerProxy<AccessManagerProxy>(accessManagerEndPoint_);
  storageFacilityProxy_ = tryConnectServerProxy<StorageFacilityProxy>(storageFacilityEndPoint_);
  transcryptorProxy_ = tryConnectServerProxy<TranscryptorProxy>(transcryptorEndPoint_);

  if (keysFilePath_.has_value()) {
    enrollmentSubject_.get_observable().subscribe(
      [keysFilePath = *keysFilePath_](const EnrolledPartyKeys& result){
        PEP_LOG(LogTag, Severity::Debug) << "Writing new keys to \"" << keysFilePath.string() << '"';
        std::ofstream sf(keysFilePath);
        boost::property_tree::ptree keysConfig;
        SerializeProperties(keysConfig, result);
        boost::property_tree::write_json(sf, keysConfig);
    });
  }
}

rxcpp::observable<PolymorphicPseudonym> CoreClient::parsePPorIdentity(const std::string& participantIdOrPP) {
  return this->parsePpsOrIdentities({ participantIdOrPP })
    .op(RxGetOne("set of polymorphic pseudonyms"))
    .map([](std::shared_ptr<std::vector<PolymorphicPseudonym>> pps) {
    assert(pps->size() == 1U);
    return pps->front();
      });
}

rxcpp::observable<std::shared_ptr<std::vector<PolymorphicPseudonym>>> CoreClient::parsePpsOrIdentities(const std::vector<std::string>& idsAndOrPps) {
  // Local pseudonyms and participant aliases must be looked up in the set of (decrypted) local pseudonyms for the access group
  auto ppsByLp = CreateRxCache([this]() {
    return this->getLocalizedPseudonyms()
      .reduce(
        std::make_shared<std::unordered_map<std::string, PolymorphicPseudonym>>(),
        [this](std::shared_ptr<std::unordered_map<std::string, PolymorphicPseudonym>> all, const LocalPseudonyms& entry) {
          auto decrypted = decryptLocalPseudonym(entry.accessGroup.value());
          all->emplace(decrypted.text(), entry.polymorphic); // Don't assert that it's emplaced; we may be processing idsAndOrPps that refer to the same participant
          return all;
        }
      );
    });
  // Participant aliases (user pseudonyms) must have the format specified in global config
  auto userPseudFormat = CreateRxCache([this]() {
    return this->getGlobalConfiguration()
      .map([](std::shared_ptr<GlobalConfiguration> globalConfig) { return globalConfig->getUserPseudonymFormat(); });
    });

  auto results = std::make_shared<std::map<size_t, PolymorphicPseudonym>>(); // The entries that we'll (fill and) return
  std::vector<rxcpp::observable<std::pair<size_t, PolymorphicPseudonym>>> entries; // RX pipelines that'll produce index+PP pairs

  // Iterate over requested idsAndOrPps
  for (size_t i = 0U; i < idsAndOrPps.size(); ++i) {
    const auto& participantIdOrPP = idsAndOrPps[i];
    if (participantIdOrPP.size() == PolymorphicPseudonym::TextLength()) { // This is a text representation of a PP: add the (index+)PP to our "results" map immediately
      [[maybe_unused]] auto emplaced = results->emplace(i, PolymorphicPseudonym::FromText(participantIdOrPP)).second;
      assert(emplaced);
    }
    else if (participantIdOrPP.size() == LocalPseudonym::TextLength()) { // This is a local pseudonym: look it up in the (RX-provided) full set of local pseudonyms
      entries.emplace_back(ppsByLp->observe()
        .map([i, participantIdOrPP](std::shared_ptr<std::unordered_map<std::string, PolymorphicPseudonym>> ppsByLp) {
          auto position = ppsByLp->find(participantIdOrPP);
          if (position == ppsByLp->cend()) {
            throw std::runtime_error("Can't find local pseudonym " + participantIdOrPP);
          }
          return std::make_pair(i, position->second);
          }));
    }
    else { // We need the user pseudonym format to determine what type of ID we're dealing with
      entries.emplace_back(userPseudFormat->observe()
        .flat_map([this, i, participantIdOrPP, ppsByLp](const UserPseudonymFormat& userPseudFormat) -> rxcpp::observable<std::pair<size_t, PolymorphicPseudonym>> {
          if (userPseudFormat.matches(participantIdOrPP)) { // This is a participant alias (aka user pseudonym): look it up in the (RX-provided) full set of local pseudonyms
            auto pseudonymStart = userPseudFormat.stripPrefix(participantIdOrPP);
            return ppsByLp->observe()
              .map([i, participantIdOrPP, pseudonymStart](std::shared_ptr<std::unordered_map<std::string, PolymorphicPseudonym>> ppsByLp) {
              auto position = find_if(*ppsByLp, [pseudonymStart](const auto& pair) {return boost::starts_with(pair.first, pseudonymStart); });
              if (position == ppsByLp->cend()) {
                throw std::runtime_error("Can't find local pseudonym matching " + participantIdOrPP);
              }
              return std::make_pair(i, position->second);
                });
          }
          else if (participantIdOrPP.size() > 100) { // This is not a specification that we can parse
            throw std::invalid_argument("Too many characters in participant identifier");
          }
          else { // This is a participant identifier (PEP ID)
            return rxcpp::observable<>::just(std::make_pair(i, this->generateParticipantPolymorphicPseudonym(participantIdOrPP)));
          }
          }));
    }
  }

  // Produce index+PP pairs for idsAndOrPps that must be parsed using RX
  return RxIterate(std::move(entries))
    .flat_map([](rxcpp::observable<std::pair<size_t, PolymorphicPseudonym>> entry) { return entry.op(RxGetOne("parsed polymorphic pseudonym")); })
    .reduce(results, [](std::shared_ptr<std::map<size_t, PolymorphicPseudonym>> results, const auto& pair) { // Add those RX-provided index+PP pairs to our "results" map, filling in the blanks
    [[maybe_unused]] auto emplaced = results->emplace(pair.first, pair.second).second;
    assert(emplaced);
    return results;
      })
    .map([](std::shared_ptr<std::map<size_t, PolymorphicPseudonym>> all) { // We now have a complete set of results: convert map<index, PP> to a vector<PP>
    auto result = std::make_shared<std::vector<PolymorphicPseudonym>>();
    result->reserve(all->size());
    for (const auto& entry : *all) {
      assert(entry.first == result->size()); // Since our "results" map is ordered by index
      result->emplace_back(entry.second);
    }
    return result;
      });
}

PolymorphicPseudonym CoreClient::generateParticipantPolymorphicPseudonym(const std::string& participantSID) {
  return PolymorphicPseudonym::FromIdentifier(systemPublicKeys_.globalPseudonymEncryptionKey, participantSID);
}

LocalPseudonym CoreClient::decryptLocalPseudonym(const EncryptedLocalPseudonym& encrypted) const {
  return encrypted.decrypt(privateKeyPseudonyms());
}

std::shared_ptr<CoreClient> CoreClient::OpenClient(const Configuration& config,
                                           std::shared_ptr<boost::asio::io_context> io_context,
                                           bool persistKeysFile) {
  Builder builder;
  builder.initialize(config, io_context, persistKeysFile);
  return builder.build();
}

void CoreClient::Builder::initialize(
    const Configuration& config,
    std::shared_ptr<boost::asio::io_context> io_context,
    bool persistKeysFile) {
  assert(io_context != nullptr && "Caller must provide an I/O context");

  try {
    this->setCaCertFilepath(config.get<std::filesystem::path>("CaCertificateFile"));
    this->setSystemPublicKeys(config.get<SystemPublicKeys>("SystemPublicKeys"));

    auto serverEndPoints = config.get_child("ServerEndPoints");

    if (auto amConfig = serverEndPoints.get<std::optional<EndPoint>>(ServerTraits::AccessManager().configNode())) {
      this->setAccessManagerEndPoint(*amConfig);
    }

    if (auto tcConfig = serverEndPoints.get<std::optional<EndPoint>>(ServerTraits::Transcryptor().configNode())) {
      this->setTranscryptorEndPoint(*tcConfig);
    }

    if (auto sfConfig = serverEndPoints.get<std::optional<EndPoint>>(ServerTraits::StorageFacility().configNode())) {
      this->setStorageFacilityEndPoint(*sfConfig);
    }

    if (persistKeysFile) {
      // See #1797: the keys file must be (read from and) written to the cwd
      // because the config's directory may be read-only (e.g. on Windows installations).
      // However, fall back to keys file at config dir, if it exists.
      // This is useful for the RegistrationServer for an integration test on base data with pepServers, for example.
      const auto workingDirKeysFile = std::filesystem::current_path() / config.get<std::string>("EnrolledPartyKeysFile");
      const auto configDirKeysFile = config.get<std::filesystem::path>("EnrolledPartyKeysFile");
      auto keysFile = !exists(workingDirKeysFile) && exists(configDirKeysFile) ? configDirKeysFile : workingDirKeysFile;

      // Ensure that CoreClient writes future enrollment data to file...
      this->setKeysFilePath(keysFile);
      // ...and try to load previously persisted keys from it
      if (exists(keysFile)) {
        try {
          Configuration keysConfig = Configuration::FromFile(keysFile);
          EnrolledPartyKeys enrolledPartyKeys = keysConfig.get<EnrolledPartyKeys>("");
          if (!enrolledPartyKeys.dataKey || !enrolledPartyKeys.pseudonymKey) {
            throw std::runtime_error("Missing keys");
          }
          this->setPrivateKeyData(*enrolledPartyKeys.dataKey);
          this->setPrivateKeyPseudonyms(*enrolledPartyKeys.pseudonymKey);
          if (enrolledPartyKeys.signingIdentity) {
            this->setSigningIdentity(MakeSharedCopy(*enrolledPartyKeys.signingIdentity));
          }
        } catch (const UnsupportedEnrollmentSchemeError& ex) {
          PEP_LOG(LogTag, Severity::Info) << "Skipped loading keys file from a different version (" << ex.what() << ")";
        }
        catch (const std::exception& ex) {
          PEP_LOG(LogTag, Severity::Info) << "Skipped loading keys file because an error occured while reading it (" << ex.what() << ")";
        }
      }
      else {
        PEP_LOG(LogTag, Severity::Info) << "Skipped loading keys file because it does not exist";
      }
    }

    this->setIoContext(io_context);
  } catch (std::exception& e) {
    PEP_LOG(LogTag, Severity::Error) << "Error with configuration file: " << e.what() << std::endl;
    std::cerr << "Error with configuration file: " << e.what() << std::endl;
    throw;
  }
}


rxcpp::observable<FakeVoid> CoreClient::getRegistrationExpiryObservable() {
  return registrationSubject_.get_observable();
}

bool CoreClient::AddServerProxy(ServerProxies& destination, const ServerTraits& traits, std::shared_ptr<const ServerProxy> proxy) {
  if (proxy != nullptr) {
    [[maybe_unused]] auto emplaced = destination.emplace(std::make_pair(traits, proxy)).second;
    assert(emplaced);
    return true;
  }

  return false;
}

const ElgamalPrivateKey& CoreClient::privateKeyPseudonyms() const {
  return privateKeyPseudonyms_ ? *privateKeyPseudonyms_ : throw std::runtime_error("Private pseudonym key not set");
}

const ElgamalPrivateKey& CoreClient::privateKeyData() const {
  return privateKeyData_ ? *privateKeyData_ : throw std::runtime_error("Private data key not set");
}

std::shared_ptr<const StorageFacilityProxy> CoreClient::getStorageFacilityProxy(bool require) const {
  return GetConstServerProxy(storageFacilityProxy_, ServerTraits::StorageFacility(), require);
}

std::shared_ptr<const TranscryptorProxy> CoreClient::getTranscryptorProxy(bool require) const {
  return GetConstServerProxy(transcryptorProxy_, ServerTraits::Transcryptor(), require);
}

std::shared_ptr<const AccessManagerProxy> CoreClient::getAccessManagerProxy(bool require) const {
  return GetConstServerProxy(accessManagerProxy_, ServerTraits::AccessManager(), require);
}

CoreClient::ServerProxies CoreClient::getServerProxies(bool requireAll) const {
  ServerProxies result;

  AddServerProxy(result, ServerTraits::AccessManager(), this->getAccessManagerProxy(requireAll));
  AddServerProxy(result, ServerTraits::StorageFacility(), this->getStorageFacilityProxy(requireAll));
  AddServerProxy(result, ServerTraits::Transcryptor(), this->getTranscryptorProxy(requireAll));

  return result;
}

std::shared_ptr<const ServerProxy> CoreClient::getServerProxy(const ServerTraits& traits) const {
  auto all = this->getServerProxies(false);
  auto position = all.find(traits);
  if (position == all.end()) {
    throw std::runtime_error("Not connected to " + traits.description());
  }
  return position->second;
}

const std::shared_ptr<boost::asio::io_context>& CoreClient::getIoContext() const {
  return ioContext_;
}

rxcpp::observable<FakeVoid> CoreClient::shutdown() {
  return rxcpp::rxs::empty<FakeVoid>()
    .merge(accessManagerProxy_ ? accessManagerProxy_->shutdown() : rxcpp::rxs::empty<FakeVoid>().as_dynamic())
    .merge(storageFacilityProxy_ ? storageFacilityProxy_->shutdown() : rxcpp::rxs::empty<FakeVoid>().as_dynamic())
    .merge(transcryptorProxy_ ? transcryptorProxy_->shutdown() : rxcpp::rxs::empty<FakeVoid>().as_dynamic())
    .last();
}

rxcpp::observable<std::shared_ptr<GlobalConfiguration>> CoreClient::getGlobalConfiguration() {
  if (globalConf_ != nullptr) {
    return rxcpp::observable<>::just(globalConf_);
  }

  return getAccessManagerProxy(true)->requestGlobalConfiguration()
    .map([this](const GlobalConfiguration& gc) {return globalConf_ = MakeSharedCopy(gc); });
}

std::shared_ptr<WorkerPool> CoreClient::getWorkerPool() {
  if (workerPool_ == nullptr)
    workerPool_ = WorkerPool::getShared();
  return workerPool_;
}

rxcpp::observable<std::shared_ptr<std::vector<std::optional<PolymorphicPseudonym>>>> CoreClient::findPpsForShortPseudonyms(const std::vector<std::string>& sps, const std::optional<StudyContext>& studyContext) {
  auto allSps = std::make_shared<std::map<std::string, std::size_t, CaseInsensitiveCompare>>();
  for (size_t i = 0U; i < sps.size(); ++i) {
    [[maybe_unused]] auto emplaced = allSps->emplace(sps[i], i).second;
    assert(emplaced);
  }

  return this->getGlobalConfiguration()
    .flat_map([this, allSps, studyContext](std::shared_ptr<pep::GlobalConfiguration> gc) {
    auto columns = std::make_shared<std::set<std::string>>();
    for (const auto& pair : *allSps) {
      const auto& shortPseudonym = pair.first;
      auto definition = gc->getShortPseudonymForValue(shortPseudonym);
      if (!definition.has_value()) {
        throw ShortPseudonymFormatError(shortPseudonym);
      }
      if (studyContext && !studyContext->matchesShortPseudonym(*definition)) {
        throw ShortPseudonymContextError(shortPseudonym, studyContext->getId());
      }
      columns->emplace(definition->getColumn().getFullName());
    }

    return this->getAccessManagerProxy()->getAccessibleParticipantGroups(true)
      .flat_map([this, allSps, columns](const ParticipantGroupAccess& access) {
      pep::EnumerateAndRetrieveData2Opts opts;
      for (const auto& [pg, modes] : access.participantGroups) {
        if (HasFlags(modes, SubjectAccessModes::Access | SubjectAccessModes::Enumerate)) {
          opts.groups.push_back(pg);
        }
      }
      if (opts.groups.empty()) {
        throw std::runtime_error("Cannot do shortpseudonym lookup. User does not have the appropriate access to any participant group");
      }
      opts.columns = *columns | to<std::vector>();

      return this->enumerateAndRetrieveData2(opts);
        });
      })
    .reduce(
      std::make_shared<std::vector<std::optional<PolymorphicPseudonym>>>(allSps->size()),
      [allSps](std::shared_ptr<std::vector<std::optional<PolymorphicPseudonym>>> result, const EnumerateAndRetrieveResult& ear) {
        assert(ear.dataSet);
        auto position = allSps->find(ear.data);
        if (position != allSps->cend()) {
          auto index = position->second;
          (*result)[index] = ear.localPseudonyms->polymorphic;
        }
        return result;
      });
}

rxcpp::observable<PolymorphicPseudonym> CoreClient::findPPforShortPseudonym(std::string shortPseudonym, const std::optional<StudyContext>& studyContext) {
  return this->findPpsForShortPseudonyms({ shortPseudonym }, studyContext)
    .map([shortPseudonym](std::shared_ptr<std::vector<std::optional<PolymorphicPseudonym>>> multiple) {
    assert(multiple->size() == 1U);
    auto result = multiple->front();
    if (!result.has_value()) {
      throw std::runtime_error("Short pseudonym " + shortPseudonym + " not found");
    }
    return *result;
      });
}

rxcpp::observable<LocalPseudonyms> CoreClient::getLocalizedPseudonyms()
{
  return this->getAccessManagerProxy()->getAccessibleParticipantGroups(true).flat_map([this](ParticipantGroupAccess participantGroupAccess) {
    RequestTicket2Opts tOpts;
    tOpts.modes = ColumnAccessModes::Read;
    tOpts.includeAccessGroupPseudonyms = true;
    for (auto& [participantGroup, modes] : participantGroupAccess.participantGroups) {
      if (HasFlags(modes, SubjectAccessModes::Access | SubjectAccessModes::Enumerate)) {
        tOpts.participantGroups.push_back(participantGroup);
      }
    }
    return requestTicket2(tOpts);
  }).flat_map([this](IndexedTicket2 ticket) {
    return RxIterate(ticket.getTicket()->open(*rootCAs_, getEnrolledGroup()).accessSubjects);
  });

}

rxcpp::observable<IndexedTicket2> CoreClient::requestTicket2(
    const RequestTicket2Opts &opts) {
  PEP_LOG(LogTag, Severity::Debug) << "requestTicket";

  if (opts.ticket != nullptr && ImpliesModes(opts.ticket->getModes(), opts.modes)
      && IsSubset(opts.participantGroups, opts.ticket->getParticipantGroups())
      && IsSubset(opts.columnGroups, opts.ticket->getColumnGroups())
      && IsSubset(opts.accessSubjects, opts.ticket->getAccessSubjects())
      && IsSubset(opts.referenceSubjects, opts.ticket->getReferenceSubjects())
      && IsSubset(opts.columns, opts.ticket->getColumns())) {
    return rxcpp::observable<>::just(*opts.ticket);
  }
  if (opts.forceTicket) {
    return rxcpp::observable<>::error<IndexedTicket2>(std::runtime_error("Query out of scope of provided Ticket"));
  }
  auto request = ClientSideTicketRequest2{
      .modes = opts.modes,
      .participantGroups = opts.participantGroups,
      .accessSubjects = opts.accessSubjects,
      .referenceSubjects = opts.referenceSubjects,
      .columnGroups = opts.columnGroups,
      .columns = opts.columns,
      .includeUserGroupPseudonyms = opts.includeAccessGroupPseudonyms
  };
  ResolveDuplicatePseudonyms(request);
  return getAccessManagerProxy(true)->requestIndexedTicket(std::move(request));
}


}
