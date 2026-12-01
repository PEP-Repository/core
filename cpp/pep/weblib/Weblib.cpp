#include <pep/async/ObservableAwaiter.hpp> // IWYU pragma: keep (for co_await on observables)
#include <pep/async/RxInstead.hpp>
#include <pep/async/RxRequireCount.hpp>
#include <pep/auth/OAuthError.hpp>
#include <pep/auth/OAuthToken.hpp>
#include <pep/accessmanager/AccessManagerProxy.hpp>
#include <pep/client/Client.hpp>
#include <pep/ticketing/ColumnAccessModes.hpp>
#include <pep/ticketing/SubjectAccessModes.hpp>
#include <pep/messaging/MessageSequence.hpp>
#include <pep/oauth-client/OAuthClient.hpp>
#include <pep/utils/Configuration.hpp>
#include <pep/utils/EnumUtils.hpp>
#include <pep/utils/Exceptions.hpp>
#include <pep/utils/ThreadUtil.hpp>
#include <pep/utils/Timestamp.hpp>

#include <pep/weblib/EmscriptenValPtr.hpp>
#include <pep/weblib/EmscriptenVectorBinding.hpp>
#include <pep/weblib/ObservableByteStream.hpp>
#include <pep/weblib/ObservableStream.hpp>
#include <pep/weblib/OnEmscriptenThread.hpp>
#include <pep/weblib/ReadableStreamMessageBatches.hpp>
#include <pep/weblib/ThreadPrintable.hpp>
#include <pep/weblib/WeblibApiPromise.hpp>
#include <pep/weblib/WeblibStructs.hpp>
#include <pep/accessmanager/AccessManagerMessages.hpp> // for ColumnAccess, ParticipantGroupAccess, IndexedTicket2
#include <pep/accessmanager/UserMessages.hpp> // for QRUser, UserQueryResponse
#include <pep/async/FakeVoid.hpp>
#include <pep/async/OnAsio.hpp>
#include <pep/auth/UserGroup.hpp>
#include <pep/content/ParticipantPersonalia.hpp>
#include <pep/core-client/CoreClient.hpp> // for RequestTicket2Opts, StoreData2Entry, DataStorageResult2
#include <pep/messaging/ConnectionStatus.hpp>
#include <pep/morphing/EnrolledPartyKeys.hpp>
#include <pep/morphing/Metadata.hpp>
#include <pep/rsk-pep/Pseudonyms.hpp>
#include <pep/utils/Log.hpp> // for Severity
#include <pep/utils/Shared.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <utility>
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <ranges>
#include <stop_token>
#include <string>
#include <unordered_set>
#include <vector>

#include <emscripten/emscripten.h>
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <boost/algorithm/hex.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/core/noncopyable.hpp>
#include <rxcpp/operators/rx-concat.hpp>
#include <rxcpp/operators/rx-distinct_until_changed.hpp>
#include <rxcpp/operators/rx-flat_map.hpp>
#include <rxcpp/operators/rx-map.hpp>
#include <rxcpp/subjects/rx-replaysubject.hpp>
#include <rxcpp/subjects/rx-subject.hpp>
#include <rxcpp/rx-lite.hpp>

using namespace pep;
using namespace pep::weblib;
using namespace emscripten;
using namespace std::literals;
using namespace std::ranges;

namespace {
const std::string LogTag = "Weblib";

/// Parameterized one-time global setup.
void Initialize(CppInitConfig config = {}) {
  static bool initialized = false;
  if (std::exchange(initialized, true)) {
    if (config != CppInitConfig{}) {
      throw std::logic_error("Weblib has already been initialized; cannot pass nonempty CppInitConfig");
    }
    return;
  }

  std::optional logLevel = Severity::Info;
  if (config.logLevel) {
    logLevel = *config.logLevel == "none" ? std::nullopt : std::optional{Logging::ParseSeverity(*config.logLevel)};
  }

  if (logLevel) {
    const bool isWeb = val::global("process").isUndefined();
    if (isWeb) {
      // Can likely be filtered via browser console (labeled 'debug', see JsConsoleLogging)
      Logging::Initialize({std::make_shared<JsConsoleLogging>(*logLevel)});
    } else {
      // Do not use console.log on Node as messages from worker threads will not immediately be printed
      // See https://github.com/nodejs/node/issues/30491
      Logging::Initialize({std::make_shared<ConsoleLogging>(*logLevel)});
    }
  } else {
    Logging::Initialize({});
  }
}

// Timestamps are passed to JS as milliseconds since the Unix epoch, like Date.getTime()
double ToJsTime(Timestamp timestamp) {
  return static_cast<double>(TicksSinceEpoch<std::chrono::milliseconds>(timestamp));
}

Timestamp FromJsTime(double millisecondsSinceEpoch) {
  return Timestamp{std::chrono::milliseconds{static_cast<std::chrono::milliseconds::rep>(millisecondsSinceEpoch)}};
}

UserGroupInfo ToUserGroupInfo(UserGroup group) {
  return UserGroupInfo{
      .name = std::move(group.name),
      .maxAuthValiditySeconds = group.maxAuthValidity.transform([](std::chrono::seconds validity) {
        return static_cast<double>(validity.count());
      }),
  };
}

UserGroup FromUserGroupInfo(UserGroupInfo group) {
  return UserGroup{
      .name = std::move(group.name),
      .maxAuthValidity = group.maxAuthValiditySeconds.transform([](double seconds) {
        return std::chrono::seconds{static_cast<std::chrono::seconds::rep>(seconds)};
      }),
  };
}

UserGroupMembership ToUserGroupMembership(QRUserGroupMembership membership) {
  return UserGroupMembership{
      .userGroup = std::move(membership.userGroup),
      .expiration = membership.expiration.transform(ToJsTime),
  };
}

User ToUser(QRUser user) {
  return User{
      .displayId = std::move(user.displayId),
      .primaryId = std::move(user.primaryId),
      .otherUids = std::move(user.otherUids),
      .groups = user.groups
        | views::as_rvalue
        | views::transform(ToUserGroupMembership)
        | to<std::vector>(),
  };
}

ColumnGroup ToColumnGroup(AmaQRColumnGroup group) {
  return ColumnGroup{
      .name = std::move(group.name),
      .columns = std::move(group.columns),
  };
}

ColumnGroupAccessModes ColumnGroupAccessModesFromEnum(const ColumnAccessModes modes){
  return {
      .read = HasFlags(modes, ColumnAccessModes::Read),
      .readMeta = HasFlags(modes, ColumnAccessModes::ReadMeta),
      .write = HasFlags(modes, ColumnAccessModes::Write),
      .writeMeta = HasFlags(modes, ColumnAccessModes::WriteMeta)
  };
}

ColumnAccessModes ColumnGroupAccessModesToEnum(const ColumnGroupAccessModes modes) {
  return FlagsIf(ColumnAccessModes::Read, modes.read)
      | FlagsIf(ColumnAccessModes::ReadMeta, modes.readMeta)
      | FlagsIf(ColumnAccessModes::Write, modes.write)
      | FlagsIf(ColumnAccessModes::WriteMeta, modes.writeMeta);
}

SubjectGroupAccessModes SubjectGroupAccessModesFromEnum(const SubjectAccessModes modes) {
  return {
      .access = HasFlags(modes, SubjectAccessModes::Access),
      .enumerate = HasFlags(modes, SubjectAccessModes::Enumerate)
  };
}

SubjectAccessModes SubjectGroupAccessModesToEnum(const SubjectGroupAccessModes modes) {
  return FlagsIf(SubjectAccessModes::Access, modes.access)
      | FlagsIf(SubjectAccessModes::Enumerate, modes.enumerate);
}

/// One entry per column group and user group, with the modes of all their access rules
std::vector<ColumnGroupAccessRuleInfo> CombineColumnGroupAccessRules(const std::vector<AmaQRColumnGroupAccessRule>& rules) {
  std::map<std::pair<std::string, std::string>, ColumnAccessModes> modesByGroups;
  for (const auto& rule : rules) {
    modesByGroups[{rule.columnGroup, rule.accessGroup}] |= ParseColumnAccessMode(rule.mode);
  }
  return modesByGroups
    | views::transform([](const auto& entry) {
      const auto& [groups, modes] = entry;
      return ColumnGroupAccessRuleInfo{
          .columnGroup = groups.first,
          .userGroup = groups.second,
          .modes = ColumnGroupAccessModesFromEnum(modes),
          .impliedOnlyModes = ColumnGroupAccessModesFromEnum(ImplicitlyGrantedModes(modes) & ~modes),
      };
    })
    | to<std::vector>();
}

/// One entry per subject group and user group, with the modes of all their access rules
std::vector<SubjectGroupAccessRuleInfo> CombineSubjectGroupAccessRules(const std::vector<AmaQRParticipantGroupAccessRule>& rules) {
  std::map<std::pair<std::string, std::string>, SubjectAccessModes> modesByGroups;
  for (const auto& rule : rules) {
    modesByGroups[{rule.participantGroup, rule.userGroup}] |= ParseSubjectAccessMode(rule.mode);
  }
  return modesByGroups
    | views::transform([](const auto& entry) {
      const auto& [groups, modes] = entry;
      return SubjectGroupAccessRuleInfo{
          .subjectGroup = groups.first,
          .userGroup = groups.second,
          .modes = SubjectGroupAccessModesFromEnum(modes),
      };
    })
    | to<std::vector>();
}

class Weblib final : public std::enable_shared_from_this<Weblib>, public SharedConstructor<Weblib>, public boost::noncopyable {
  friend class SharedConstructor;

  Configuration clientConfig_;
  std::shared_ptr<Client> client_;

  std::optional<rxcpp::observe_on_one_worker> asioWorker_, emscriptenMainWorker_;

  bool shutdownStarted_ = false;
  // Completes (on the event loop thread) when io_context has stopped running
  rxcpp::subjects::subject<FakeVoid> ioContextStopped_;

  // Destruct these first to stop io_service
  std::jthread thread_;
  // Destruct before thread
  std::optional<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>> workGuard_;

  Weblib() {
    Initialize();

    // Set up event loop
    auto io_context = std::make_shared<boost::asio::io_context>();
    workGuard_.emplace(make_work_guard(*io_context));
    asioWorker_.emplace(ObserveOnAsio(*io_context));
    emscriptenMainWorker_.emplace(observe_on_emscripten_main_thread());

    clientConfig_ = Configuration::FromFile("ClientConfig.json");

    // Start client
    client_ = Client::OpenClient(clientConfig_, std::move(io_context));
    // Run event loop in background thread. Calls from JS will still come from the main thread.
    thread_ = std::jthread([io_context = client_->getIoContext(), stopped = ioContextStopped_.get_subscriber()](std::stop_token stop) {
      ThreadName::Set("Client");
      PEP_LOG(LogTag, Severity::Debug) << "starting io_context " << io_context << " on thread " << ThreadPrintable{};
      std::stop_callback onStop(std::move(stop), [io_context] {
        PEP_LOG(LogTag, Severity::Debug) << "stopping io_context...";
        io_context->stop();
      });
      io_context->run();
      PEP_LOG(LogTag, Severity::Debug) << "io_context stopped";
      // Do this last, so that the main thread can join us without (significant) blocking
      stopped.on_completed();
    });
  }

  rxcpp::observable<bool> connectionStatusChange() const {
    auto disconnectedServers = std::make_shared<std::unordered_set<std::string>>();

    auto serverConnectionStatuses = client_->getServerProxies(true)
        | views::transform([](const auto& entry) {
          auto& [traits, proxy] = entry;
          return proxy->connectionStatus()
              .map([name = traits.description()](ConnectionStatus status) {
                return std::pair{name, status};
              });
        });

    auto mergedConnectionStatuses = std::reduce(serverConnectionStatuses.begin(), serverConnectionStatuses.end(),
      rxcpp::observable<>::empty<std::pair<std::string, ConnectionStatus>>().as_dynamic(),
      [](const auto& obs1, const auto& obs2) { return obs1.merge(obs2); });

    return mergedConnectionStatuses
        .map([disconnectedServers = std::move(disconnectedServers)]
        (const std::pair<std::string, ConnectionStatus>& pair) {
              auto& [server, status] = pair;
              if (status.connected) {
                PEP_LOG(LogTag, Severity::Debug) << "Reconnected to " << server;
                disconnectedServers->erase(server);
              } else {
                if (disconnectedServers->insert(server).second) {
                  PEP_LOG(LogTag, Severity::Debug) << "Lost connection to " << server;
                }
              }
              return disconnectedServers->empty();
            }).distinct_until_changed();
  }

  /// Call this to make sure state is only accessed from the io_context thread
  rxcpp::observable<std::shared_ptr<Weblib>> onIoThread() {
    return rxcpp::observable<>::just(shared_from_this())
        .subscribe_on(*asioWorker_);
  }

  /// Run \p mutate on the io_context thread
  WeblibApiVoidPromise mutateAccessManager(std::function<rxcpp::observable<FakeVoid>(const AccessManagerProxy&)> mutate) {
    co_await onIoThread()
        .flat_map([mutate = std::move(mutate)](const std::shared_ptr<Weblib>& self) {
          return mutate(*self->client_->getAccessManagerProxy());
        });
  }

  /// Run \p mutate on the io_context thread, with \p subject parsed into a polymorphic pseudonym.
  /// \param subject Participant identifier, polymorphic pseudonym or (brief) local pseudonym
  WeblibApiVoidPromise mutateAccessManagerForSubject(std::string subject,
      std::function<rxcpp::observable<FakeVoid>(const AccessManagerProxy&, const PolymorphicPseudonym&)> mutate) {
    co_await onIoThread()
        .flat_map([subject = std::move(subject), mutate = std::move(mutate)](const std::shared_ptr<Weblib>& self) {
          return self->client_->parsePPorIdentity(subject)
              .flat_map([self, mutate](const PolymorphicPseudonym& pp) {
                return mutate(*self->client_->getAccessManagerProxy(), pp);
              });
        });
  }

public:
  /// \brief Close server connections and stop the event loop, without blocking the main thread.
  /// \details Await this before calling the destructor, which would otherwise synchronously join the event loop thread.
  /// That can deadlock when the event loop thread is waiting for the main thread.
  WeblibApiVoidPromise shutdown() {
    if (std::exchange(shutdownStarted_, true)) {
      throw std::logic_error("Weblib was already shut down");
    }
    const auto keepAlive = shared_from_this();

    std::exception_ptr clientShutdownError;
    try {
      co_await onIoThread()
          .flat_map([](const std::shared_ptr<Weblib>& self) {
            return self->client_->shutdown();
          }).op(RxInstead(FakeVoid{}) /*make nonempty*/);
    } catch (...) {
      clientShutdownError = std::current_exception();
    }
    if (clientShutdownError) {
      PEP_LOG(LogTag, Severity::Warning) << "Problem closing server connections, forcefully stopping: "
          << GetExceptionMessage(clientShutdownError);
    }

    workGuard_.reset();
    thread_.request_stop(); // Stops io_context
    co_await ioContextStopped_.get_observable().op(RxInstead(FakeVoid{}) /*make nonempty*/);
    // Thread has (almost) exited at this point
    thread_.join();
    PEP_LOG(LogTag, Severity::Debug) << "shut down";
  }

  /// Register \p callback to be called when the connection status changes.
  /// \param callback <code>(connected: bool) => void</code>
  void onStatusChange(val callback) {
    connectionStatusChange() // Safe to call outside io_context thread
        .observe_on(*emscriptenMainWorker_)
        // Even move constructor only allowed on main thread, avoid calling it when copying lambda
        .subscribe([callback = EmscriptenValPtr(std::move(callback))](bool connected) {
          (*callback)(connected);
        });
  }

  /// \returns \c Promise<EnrolledUser>
  WeblibApiPromise getEnrolledUser() {
    co_return co_await onIoThread()
      .map([](const std::shared_ptr<Weblib>& self) -> std::optional<EnrolledUser> {
        if (self->client_->getEnrolled()) {
          return EnrolledUser{
              .userGroup = self->client_->getEnrolledGroup(),
              .user = self->client_->getEnrolledUser(),
          };
        }
        return {};
      });
  }

  WeblibApiVoidPromise unenroll() {
    co_await onIoThread()
      .map([](const std::shared_ptr<Weblib>& self) {
        self->client_->unenroll();
        return FakeVoid{};
      });
  }

  /// Helper object for OAuth authentication flow
  class OAuthClient {
    std::string redirectUri_;
    std::string state_;
    val openAuthPage_;

    rxcpp::subjects::replay<AuthorizationResult, decltype(asioWorker_)::value_type> authorizationCodeChan_;
    rxcpp::observable<FakeVoid> run_;

    // Still called on main thread
    rxcpp::observable<AuthorizationResult> authorizationMethod(
        const std::shared_ptr<boost::asio::io_context>&,
        const pep::OAuthClient::GetAuthorizeUriFn& getAuthorizeUri) {
      openAuthPage_(getAuthorizeUri(redirectUri_, state_));
      // Would be nice to let openAuthPage return a promise,
      // but then we have to add full observable coroutine support,
      // plus val::awaiter currently only works inside val::promise_type, so callback it is
      return authorizationCodeChan_.get_observable();
    }

    void startRun(const std::shared_ptr<Weblib>& weblib) {
      auto oAuthClient = pep::OAuthClient::Create(pep::OAuthClient::Parameters{
        .ioContext = weblib->client_->getIoContext(),
        .config = weblib->clientConfig_.get_child("OAuthServer"),
        .authorizationMethod = std::bind_front(&OAuthClient::authorizationMethod, this),
      });

      run_ = oAuthClient->run()
          .flat_map([weblib](const AuthorizationResult& res) {
            if (res) {
              return weblib->client_->enrollUser(*res);
            } else {
              std::rethrow_exception(res.exception());
            }
          })
          .map([](const EnrolledPartyKeys&) {
            PEP_LOG(LogTag, Severity::Info) << "Completed enrollment!";
            return FakeVoid{};
          });
    }

  public:
    OAuthClient(const std::shared_ptr<Weblib>& weblib, std::string redirectUri, std::string state, val openAuthPage)
      : redirectUri_(std::move(redirectUri)),
        state_(std::move(state)),
        openAuthPage_(std::move(openAuthPage)),
        authorizationCodeChan_(*weblib->asioWorker_) {
      startRun(weblib);
    }

    /// Call on successful authentication
    WeblibApiVoidPromise completeAuthentication(std::string code) {
      PEP_LOG(LogTag, Severity::Debug) << "completeAuthentication";
      rxcpp::observable<>::just(AuthorizationResult::Success(std::move(code)))
          .subscribe(authorizationCodeChan_.get_subscriber());
      co_await run_;
    }

    /// Call on authentication failure
    WeblibApiVoidPromise failAuthentication(std::string error, std::string errorDescription) {
      PEP_LOG(LogTag, Severity::Debug) << "failAuthentication";
      rxcpp::observable<>::just(AuthorizationResult::Failure(std::make_exception_ptr(
              OAuthError(std::move(error), std::move(errorDescription)))))
          .subscribe(authorizationCodeChan_.get_subscriber());
      co_await run_;
    }
  };

  /// Start OAuth authentication flow
  OAuthClient authenticate(std::string redirectUri, std::string state, val openAuthPage) {
    PEP_LOG(LogTag, Severity::Debug) << "authenticate";
    return OAuthClient(shared_from_this(), std::move(redirectUri), std::move(state), std::move(openAuthPage));
  }

  WeblibApiVoidPromise authenticateWithToken(std::string token) {
    co_await onIoThread()
      .flat_map([token = std::move(token)](const std::shared_ptr<Weblib>& self) {
        return self->client_->enrollUser(token).op(RxInstead(FakeVoid{}));
      });
  }

  /// For development use: generate OAuth token from secret
  auto internalGenerateToken(const std::string& tokenSecretHex, const std::string& userGroup) {
    using namespace std::chrono;
    auto now = TimeNow<sys_seconds>();
    return OAuthToken::Generate(
        boost::algorithm::unhex(tokenSecretHex),
        "weblib",
        userGroup,
        now,
        now + days{1})
      .getSerializedForm();
  }

  /// Lists column groups the enrolled user has access to, with the access modes,
  /// like <code>pepcli query column-access</code>. By default all groups with any access, with implied modes,
  /// e.g. "read" implies "read-meta".
  /// \returns \c Promise<AccessibleColumnGroup[]>
  WeblibApiPromise listColumns(ListColumnsQuery query) {
    co_return co_await onIoThread()
        .flat_map([
          includeImplicitlyGranted = query.includeImplicitlyGranted.value_or(true),
          requireModes = ColumnGroupAccessModesToEnum(query.requireModes)
         ](const std::shared_ptr<Weblib>& self) {
          return self->client_->getAccessManagerProxy()->getAccessibleColumns(includeImplicitlyGranted, requireModes);
        })
        .map([](const ColumnAccess& access) {
          return access.columnGroups
            | views::transform([&](const auto& entry) {
              const auto& [name, columnGroup] = entry;
              return AccessibleColumnGroup{
                  .name = name,
                  .modes = ColumnGroupAccessModesFromEnum(columnGroup.modes),
                  .columns = to<std::vector>(SafeIndexInto(columnGroup.columns.indices, access.columns)),
              };
            })
            | to<std::vector>();
        });
  }

  /// Lists subject groups the enrolled user has any access to, with the access modes
  /// \returns \c Promise<SubjectGroup[]>
  WeblibApiPromise listSubjectGroups() {
    co_return co_await onIoThread()
        .flat_map([](const std::shared_ptr<Weblib>& self) {
          return self->client_->getAccessManagerProxy()->getAccessibleParticipantGroups(true);
        }).map([](const ParticipantGroupAccess& access) {
          return access.participantGroups
            | views::transform([](const auto& entry) {
              const auto& [name, modes] = entry;
              return SubjectGroup{
                  .name = name,
                  .modes = SubjectGroupAccessModesFromEnum(modes),
              };
            })
            | to<std::vector>();
        });
  }

  /// \returns \c ReadableStream<CellEntry>
  auto list(ListQuery query) {
    return CreateReadableStreamOnMain(
        onIoThread()
        .flat_map([query = MakeSharedCopy(std::move(query))](const std::shared_ptr<Weblib>& self) {
          auto pps = query->subjects
                     ? self->client_->parsePpsOrIdentities(*query->subjects)
                       .op(RxGetOne("PolymorphicPseudonym vector"))
                       .as_dynamic()
                     : rxcpp::observable<>::just(std::make_shared<std::vector<PolymorphicPseudonym>>())
                       .as_dynamic();

          return pps.flat_map([self, query](const std::shared_ptr<std::vector<PolymorphicPseudonym>>& pps) {
            return self->client_->requestTicket2(RequestTicket2Opts{
                .participantGroups = std::move(query->subjectGroups).value_or(std::vector<std::string>{}),
                .accessSubjects = std::move(*pps),
                .referenceSubjects = {},
                .columnGroups = std::move(query->columnGroups).value_or(std::vector<std::string>{}),
                .columns = std::move(query->columns).value_or(std::vector<std::string>{}),
                .modes = pep::ParseColumnAccessMode(query->mode.value_or("read")),
                .includeAccessGroupPseudonyms = true,
              });
          });
        })
        .flat_map([client = client_](const IndexedTicket2& indexedTicket) {
          return client->enumerateData(indexedTicket.getTicket())
            .flat_map([](std::vector<std::shared_ptr<EnumerateResult>> chunk) {
              return rxcpp::observable<>::iterate(std::move(chunk));
            })
            .map([signedTicket = indexedTicket.getTicket()](std::shared_ptr<EnumerateResult> result) {
              return CellEntry{std::move(result), signedTicket};
            });
        })
      );
  }

  /// \returns \c ReadableStream<CellData>
  auto retrieve(std::vector<const CellEntry*> entries) {
    return CreateReadableStreamOnMain(
        onIoThread()
        .flat_map([entries = MakeSharedCopy(std::move(entries))](
            const std::shared_ptr<Weblib>& self) -> rxcpp::observable<CellData> {
              if (entries->empty()) { return rxcpp::observable<>::empty<CellData>(); }

              auto signedTicket = entries->front()->ticket;
              if (!all_of(*entries, [&signedTicket](const CellEntry* entry) {
                return entry->ticket == signedTicket;
              })) {
                throw std::invalid_argument("Entry tickets differ. Can only retrieve entries from the same list call.");
              }

              //TODO Add ability to retrieve metadata. Should this method be split with an explicit getKeys?
              auto pageBatches = self->client_->retrieveData(
                  self->client_->getKeys(
                      rxcpp::observable<>::iterate(
                          *entries | views::transform(&CellEntry::inner) | to<std::vector>()),
                      signedTicket),
                  signedTicket);
              return rxcpp::observable<>::just(entries)
                  .observe_on(*self->emscriptenMainWorker_)
                  .flat_map([self, pageBatches](const std::shared_ptr<std::vector<const CellEntry*>>& entries) {

                    auto cellStreams = std::make_shared<std::vector<rxcpp::subjects::subject<std::string>>>(entries->size());

                    std::vector<CellData> cellDatas;
                    cellDatas.reserve(entries->size());
                    for (std::size_t cellNum{}; cellNum < entries->size(); ++cellNum) {
                      cellDatas.emplace_back((*entries)[cellNum],
                          CreateReadableByteStream((*cellStreams)[cellNum].get_observable(),
                            messaging::DefaultPageSizeRelease));
                    }

                    pageBatches
                        //TODO Do not request all batches at once, by implementing `pull` with ReadableStream!
                        .concat()
                        .observe_on(*self->emscriptenMainWorker_)
                        .subscribe(
                            // on next
                            [cellStreams](RetrievePage page) noexcept {
                              auto stream = (*cellStreams)[page.fileIndex].get_subscriber();
                              if (!page.content.empty()) {
                                stream.on_next(std::move(page.content));
                              }
                              if (page.last) { stream.on_completed(); }
                            },
                            // on error
                            [cellStreams](const std::exception_ptr& ex) noexcept {
                              PEP_LOG(LogTag, Severity::Debug) << "Error retrieving file pages: " << GetExceptionMessage(ex);
                              for (auto& stream: *cellStreams) {
                                // Only when on_completed has not been called
                                if (stream.get_subscription().is_subscribed()) {
                                  stream.get_subscriber().on_error(ex);
                                }
                              }
                              PEP_LOG(LogTag, Severity::Debug) << "Closed non-completed streams";
                            },
                            // on completed
                            [cellStreams]() noexcept {
                              for ([[maybe_unused]] auto& stream: *cellStreams) {
                                assert(!stream.get_subscription().is_subscribed()
                                    && "Not all files were completed?");
                              }
                              PEP_LOG(LogTag, Severity::Debug) << "Completed retrieve";
                            });
                    return rxcpp::observable<>::iterate(std::move(cellDatas));
                  });
            })
        );
  }

  /// \returns \c Promise<string>
  WeblibApiPromise registerParticipant(weblib::ParticipantPersonalia personalia, bool isTestParticipant) {
    pep::ParticipantPersonalia personaliaClass{
      std::move(personalia.firstName),
      std::move(personalia.middleName),
      std::move(personalia.lastName),
      std::move(personalia.dateOfBirth),
    };
    co_return co_await onIoThread()
        .flat_map([personalia = std::move(personaliaClass), isTestParticipant](const std::shared_ptr<Weblib>& self) {
          return self->client_->registerParticipant(personalia, isTestParticipant);
        });
  }

  /// Find the subject with the supplied reference ID.
  /// Requires read access to the reference ID's column, and access + enumerate on a subject group containing the subject.
  /// \returns \c Promise<string>: the subject's polymorphic pseudonym, as text
  WeblibApiPromise findSubjectByReferenceId(std::string referenceId) {
    co_return co_await onIoThread()
        .flat_map([referenceId = std::move(referenceId)](const std::shared_ptr<Weblib>& self) {
          return self->client_->findPPforShortPseudonym(referenceId);
        })
        .map([](const PolymorphicPseudonym& pp) {
          return pp.text();
        });
  }

  /// \returns \c Promise<StoreResult>
  WeblibApiPromise store(StoreQuery query) {
    // We're still on the main thread here: decide how the data will be produced
    messaging::MessageBatches batches =
        ReadableStreamToMessageBatches(std::move(query.reader), messaging::DefaultPageSize, *asioWorker_);

    // Capture the members separately, so that the query (holding a val) does not cross to the io thread
    co_return co_await onIoThread()
        .flat_map([subject = std::move(query.subject), column = std::move(query.column),
                   metadata = std::move(query.metadata), batches = std::move(batches)](const std::shared_ptr<Weblib>& self) {
          return self->client_->parsePPorIdentity(subject)
              .flat_map([self, column, metadata, batches](const PolymorphicPseudonym& pp) {
                StoreData2Entry entry(std::make_shared<PolymorphicPseudonym>(pp), column, batches);
                for (const auto& [key, value] : metadata) {
                  entry.xMetadata.emplace(key, MetadataXEntry::FromPlaintext(value, false, false));
                }

                return self->client_->storeData2({entry}, StoreData2Opts{})
                    .map([](const DataStorageResult2& result) {
                      return StoreResult{
                        .id = boost::algorithm::hex(result.ids[0])
                      };
                    });
              });
        });
  }

  /// List users and user groups, as of the current server time. Empty filters match everything.
  /// \returns \c Promise<UserQueryResult>
  WeblibApiPromise listUsers(std::string groupFilter, std::string userFilter) {
    co_return co_await onIoThread()
        .flat_map([query = UserQuery{.at = std::nullopt, .groupFilter = std::move(groupFilter), .userFilter = std::move(userFilter)}](
            const std::shared_ptr<Weblib>& self) {
          return self->client_->getAccessManagerProxy()->userQuery(query);
        })
        .map([](UserQueryResponse response) {
          return UserQueryResult{
              .users = response.users
                | views::as_rvalue
                | views::transform(ToUser)
                | to<std::vector>(),
              .userGroups = response.userGroups
                | views::as_rvalue
                | views::transform(ToUserGroupInfo)
                | to<std::vector>(),
          };
        });
  }

  WeblibApiVoidPromise createUser(std::string uid) {
    return mutateAccessManager([uid = std::move(uid)](const AccessManagerProxy& am) {
      return am.createUser(uid);
    });
  }

  WeblibApiVoidPromise removeUser(std::string uid) {
    return mutateAccessManager([uid = std::move(uid)](const AccessManagerProxy& am) {
      return am.removeUser(uid);
    });
  }

  WeblibApiVoidPromise addUserIdentifier(std::string existingUid, std::string newUid, bool isPrimaryId, bool isDisplayId) {
    return mutateAccessManager([existingUid = std::move(existingUid), newUid = std::move(newUid), isPrimaryId, isDisplayId](
        const AccessManagerProxy& am) {
      return am.addUserIdentifier(existingUid, newUid, isPrimaryId, isDisplayId);
    });
  }

  WeblibApiVoidPromise removeUserIdentifier(std::string uid) {
    return mutateAccessManager([uid = std::move(uid)](const AccessManagerProxy& am) {
      return am.removeUserIdentifier(uid);
    });
  }

  WeblibApiVoidPromise setUserPrimaryId(std::string uid) {
    return mutateAccessManager([uid = std::move(uid)](const AccessManagerProxy& am) {
      return am.setUserPrimaryId(uid);
    });
  }

  WeblibApiVoidPromise unsetUserPrimaryId(std::string uid) {
    return mutateAccessManager([uid = std::move(uid)](const AccessManagerProxy& am) {
      return am.unsetUserPrimaryId(uid);
    });
  }

  WeblibApiVoidPromise setUserDisplayId(std::string uid) {
    return mutateAccessManager([uid = std::move(uid)](const AccessManagerProxy& am) {
      return am.setUserDisplayId(uid);
    });
  }

  WeblibApiVoidPromise createUserGroup(UserGroupInfo group) {
    return mutateAccessManager([group = FromUserGroupInfo(std::move(group))](const AccessManagerProxy& am) {
      return am.createUserGroup(group);
    });
  }

  WeblibApiVoidPromise modifyUserGroup(UserGroupInfo group) {
    return mutateAccessManager([group = FromUserGroupInfo(std::move(group))](const AccessManagerProxy& am) {
      return am.modifyUserGroup(group);
    });
  }

  WeblibApiVoidPromise removeUserGroup(std::string name) {
    return mutateAccessManager([name = std::move(name)](const AccessManagerProxy& am) {
      return am.removeUserGroup(name);
    });
  }

  /// \param expiration Milliseconds since the Unix epoch, or no expiration when undefined
  WeblibApiVoidPromise addUserToGroup(std::string uid, std::string group, std::optional<double> expiration) {
    return mutateAccessManager([uid = std::move(uid), group = std::move(group), expiration = expiration.transform(FromJsTime)](
        const AccessManagerProxy& am) {
      return am.addUserToGroup(uid, group, expiration);
    });
  }

  WeblibApiVoidPromise removeUserFromGroup(std::string uid, std::string group, bool blockTokens) {
    return mutateAccessManager([uid = std::move(uid), group = std::move(group), blockTokens](const AccessManagerProxy& am) {
      return am.removeUserFromGroup(uid, group, blockTokens);
    });
  }

  /// \param expiration Milliseconds since the Unix epoch, or no expiration when undefined
  WeblibApiVoidPromise updateUserGroupExpiration(std::string uid, std::string group, std::optional<double> expiration) {
    return mutateAccessManager([uid = std::move(uid), group = std::move(group), expiration = expiration.transform(FromJsTime)](
        const AccessManagerProxy& am) {
      return am.updateExpiration(uid, group, expiration);
    });
  }

  /// List columns, column groups, subject groups and access rules, as of the current server time.
  /// \returns \c Promise<AccessManagerState>
  WeblibApiPromise queryAccessManager(AccessManagerFilter filter) {
    co_return co_await onIoThread()
        .flat_map([query = AmaQuery{
                       .at = filter.pointInTime.transform(FromJsTime),
                       .columnFilter = std::move(filter.column).value_or(""),
                       .columnGroupFilter = std::move(filter.columnGroup).value_or(""),
                       .participantGroupFilter = std::move(filter.subjectGroup).value_or(""),
                       .userGroupFilter = std::move(filter.userGroup).value_or(""),
                   }](const std::shared_ptr<Weblib>& self) {
          return self->client_->getAccessManagerProxy()->amaQuery(query);
        })
        .map([](AmaQueryResponse response) {
          return AccessManagerState{
              .columns = response.columns
                | views::as_rvalue
                | views::transform(&AmaQRColumn::name)
                | to<std::vector>(),
              .columnGroups = response.columnGroups
                | views::as_rvalue
                | views::transform(ToColumnGroup)
                | to<std::vector>(),
              .columnGroupAccessRules = CombineColumnGroupAccessRules(response.columnGroupAccessRules),
              .subjectGroups = response.participantGroups
                | views::as_rvalue
                | views::transform(&AmaQRParticipantGroup::name)
                | to<std::vector>(),
              .subjectGroupAccessRules = CombineSubjectGroupAccessRules(response.participantGroupAccessRules),
          };
        });
  }

  WeblibApiVoidPromise createColumn(std::string name) {
    return mutateAccessManager([name = std::move(name)](const AccessManagerProxy& am) {
      return am.amaCreateColumn(name);
    });
  }

  WeblibApiVoidPromise removeColumn(std::string name) {
    return mutateAccessManager([name = std::move(name)](const AccessManagerProxy& am) {
      return am.amaRemoveColumn(name);
    });
  }

  WeblibApiVoidPromise createColumnGroup(std::string name) {
    return mutateAccessManager([name = std::move(name)](const AccessManagerProxy& am) {
      return am.amaCreateColumnGroup(name);
    });
  }

  /// \param force Also remove the group's column memberships and access rules. Without it, removal fails if there are any
  WeblibApiVoidPromise removeColumnGroup(std::string name, bool force) {
    return mutateAccessManager([name = std::move(name), force](const AccessManagerProxy& am) {
      return am.amaRemoveColumnGroup(name, force);
    });
  }

  WeblibApiVoidPromise addColumnToGroup(std::string column, std::string columnGroup) {
    return mutateAccessManager([column = std::move(column), columnGroup = std::move(columnGroup)](
        const AccessManagerProxy& am) {
      return am.amaAddColumnToGroup(column, columnGroup);
    });
  }

  WeblibApiVoidPromise removeColumnFromGroup(std::string column, std::string columnGroup) {
    return mutateAccessManager([column = std::move(column), columnGroup = std::move(columnGroup)](
        const AccessManagerProxy& am) {
      return am.amaRemoveColumnFromGroup(column, columnGroup);
    });
  }

  WeblibApiVoidPromise createSubjectGroup(std::string name) {
    return mutateAccessManager([name = std::move(name)](const AccessManagerProxy& am) {
      return am.amaCreateParticipantGroup(name);
    });
  }

  /// \param force Also remove the group's subject memberships and access rules. Without it, removal fails if there are any
  WeblibApiVoidPromise removeSubjectGroup(std::string name, bool force) {
    return mutateAccessManager([name = std::move(name), force](const AccessManagerProxy& am) {
      return am.amaRemoveParticipantGroup(name, force);
    });
  }

  /// \param subject Participant identifier, polymorphic pseudonym or (brief) local pseudonym
  WeblibApiVoidPromise addSubjectToGroup(std::string subjectGroup, std::string subject) {
    return mutateAccessManagerForSubject(std::move(subject), [subjectGroup = std::move(subjectGroup)](
        const AccessManagerProxy& am, const PolymorphicPseudonym& pp) {
      return am.amaAddParticipantToGroup(subjectGroup, pp);
    });
  }

  /// \param subject Participant identifier, polymorphic pseudonym or (brief) local pseudonym
  WeblibApiVoidPromise removeSubjectFromGroup(std::string subjectGroup, std::string subject) {
    return mutateAccessManagerForSubject(std::move(subject), [subjectGroup = std::move(subjectGroup)](
        const AccessManagerProxy& am, const PolymorphicPseudonym& pp) {
      return am.amaRemoveParticipantFromGroup(subjectGroup, pp);
    });
  }

  /// \param mode The mode of the rule: exactly one flag set
  WeblibApiVoidPromise createColumnGroupAccessRule(std::string columnGroup, std::string userGroup, ColumnGroupAccessModes mode) {
    return mutateAccessManager([columnGroup = std::move(columnGroup), userGroup = std::move(userGroup),
                                mode = ToSingleString(ColumnGroupAccessModesToEnum(mode))](const AccessManagerProxy& am) {
      return am.amaCreateColumnGroupAccessRule(columnGroup, userGroup, mode);
    });
  }

  /// \param mode The mode of the rule: exactly one flag set
  WeblibApiVoidPromise removeColumnGroupAccessRule(std::string columnGroup, std::string userGroup, ColumnGroupAccessModes mode) {
    return mutateAccessManager([columnGroup = std::move(columnGroup), userGroup = std::move(userGroup),
                                mode = ToSingleString(ColumnGroupAccessModesToEnum(mode))](const AccessManagerProxy& am) {
      return am.amaRemoveColumnGroupAccessRule(columnGroup, userGroup, mode);
    });
  }

  /// \param mode The mode of the rule: exactly one flag set
  WeblibApiVoidPromise createSubjectGroupAccessRule(std::string subjectGroup, std::string userGroup, SubjectGroupAccessModes mode) {
    return mutateAccessManager([subjectGroup = std::move(subjectGroup), userGroup = std::move(userGroup),
                                mode = ToSingleString(SubjectGroupAccessModesToEnum(mode))](const AccessManagerProxy& am) {
      return am.amaCreateGroupAccessRule(subjectGroup, userGroup, mode);
    });
  }

  /// \param mode The mode of the rule: exactly one flag set
  WeblibApiVoidPromise removeSubjectGroupAccessRule(std::string subjectGroup, std::string userGroup, SubjectGroupAccessModes mode) {
    return mutateAccessManager([subjectGroup = std::move(subjectGroup), userGroup = std::move(userGroup),
                                mode = ToSingleString(SubjectGroupAccessModesToEnum(mode))](const AccessManagerProxy& am) {
      return am.amaRemoveGroupAccessRule(subjectGroup, userGroup, mode);
    });
  }
};

void ExitRuntime() { ::emscripten_force_exit(0); }

EMSCRIPTEN_BINDINGS(weblib) {
  class_<Weblib>("Weblib")
      .smart_ptr_constructor("Weblib", &Weblib::Create<>)
      .function("shutdown", &Weblib::shutdown)
      .function("onStatusChange", &Weblib::onStatusChange)
      .function("getEnrolledUser", &Weblib::getEnrolledUser)
      .function("unenroll", &Weblib::unenroll)
      .function("authenticate", &Weblib::authenticate)
      .function("authenticateWithToken", &Weblib::authenticateWithToken)
      .function("internalGenerateToken", &Weblib::internalGenerateToken)
      .function("listColumns", &Weblib::listColumns)
      .function("listSubjectGroups", &Weblib::listSubjectGroups)
      .function("registerParticipant", &Weblib::registerParticipant)
      .function("findSubjectByReferenceId", &Weblib::findSubjectByReferenceId)
      .function("store", &Weblib::store)
      .function("list", &Weblib::list)
      .function("retrieve", &Weblib::retrieve)
      .function("listUsers", &Weblib::listUsers)
      .function("createUser", &Weblib::createUser)
      .function("removeUser", &Weblib::removeUser)
      .function("addUserIdentifier", &Weblib::addUserIdentifier)
      .function("removeUserIdentifier", &Weblib::removeUserIdentifier)
      .function("setUserPrimaryId", &Weblib::setUserPrimaryId)
      .function("unsetUserPrimaryId", &Weblib::unsetUserPrimaryId)
      .function("setUserDisplayId", &Weblib::setUserDisplayId)
      .function("createUserGroup", &Weblib::createUserGroup)
      .function("modifyUserGroup", &Weblib::modifyUserGroup)
      .function("removeUserGroup", &Weblib::removeUserGroup)
      .function("addUserToGroup", &Weblib::addUserToGroup)
      .function("removeUserFromGroup", &Weblib::removeUserFromGroup)
      .function("updateUserGroupExpiration", &Weblib::updateUserGroupExpiration)
      .function("queryAccessManager", &Weblib::queryAccessManager)
      .function("createColumn", &Weblib::createColumn)
      .function("removeColumn", &Weblib::removeColumn)
      .function("createColumnGroup", &Weblib::createColumnGroup)
      .function("removeColumnGroup", &Weblib::removeColumnGroup)
      .function("addColumnToGroup", &Weblib::addColumnToGroup)
      .function("removeColumnFromGroup", &Weblib::removeColumnFromGroup)
      .function("createSubjectGroup", &Weblib::createSubjectGroup)
      .function("removeSubjectGroup", &Weblib::removeSubjectGroup)
      .function("addSubjectToGroup", &Weblib::addSubjectToGroup)
      .function("removeSubjectFromGroup", &Weblib::removeSubjectFromGroup)
      .function("createColumnGroupAccessRule", &Weblib::createColumnGroupAccessRule)
      .function("removeColumnGroupAccessRule", &Weblib::removeColumnGroupAccessRule)
      .function("createSubjectGroupAccessRule", &Weblib::createSubjectGroupAccessRule)
      .function("removeSubjectGroupAccessRule", &Weblib::removeSubjectGroupAccessRule)
  ;
  class_<Weblib::OAuthClient>("OAuthClient")
      .function("completeAuthentication", &Weblib::OAuthClient::completeAuthentication)
      .function("failAuthentication", &Weblib::OAuthClient::failAuthentication)
  ;
  register_optional<EnrolledUser>();

  function("initialize", &Initialize);
  function("exit", &ExitRuntime);
}
}

int main() {
  // See limitations: https://emscripten.org/docs/porting/exceptions.html#limitations-regarding-std-terminate
  std::set_terminate([] {
    try {
      std::exception_ptr ex = std::current_exception();
      if (!ex) {
        std::cerr << "Originally thrown exception could not be retrieved in WASM EH, see https://github.com/emscripten-core/emscripten/issues/23779\n"
          << "Either add a 'caught exception' breakpoint in the debugger or switch to Emscripten EH" << std::endl;
      }
      std::cerr << "Error: " << GetExceptionMessage(std::move(ex)) << std::endl; //NOLINT(performance-move-const-arg) libc++ doesn't support moving exception_ptr
    } catch (...) {
      /*ignore: we did what we could*/
    }
    std::abort();
  });

  // We exit `main`, but keep the runtime alive. That is, global destructors are not run,
  // and all other threads will keep running (in their WebWorkers),
  // and we can still call from JS into the main WebWorker.
  // See https://emscripten.org/docs/api_reference/emscripten.h.html#c.emscripten_exit_with_live_runtime
  // JS will call into our `exit` binding that will actually shut down the application.
  ::emscripten_exit_with_live_runtime();
}
