#include <pep/server/NetworkedServer.hpp>
#include <pep/messaging/BinaryProtocol.hpp>
#include <pep/utils/Configuration.hpp>
#include <pep/utils/Exceptions.hpp>
#include <pep/crypto/X509Certificate.hpp> // for X509RootCertificates
#include <pep/crypto/X509IdentityFiles.hpp>
#include <pep/messaging/Connection.hpp>
#include <pep/messaging/Node.hpp>
#include <pep/server/Server.hpp>
#include <pep/utils/Event.hpp>
#include <pep/utils/LifeCycler.hpp>
#include <pep/utils/Log.hpp> // for Severity

#include <boost/asio/io_context.hpp>

#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <utility>

namespace pep {

namespace {

const std::string LogTag = "Networked server";

std::shared_ptr<messaging::Node> CreateNetworkingNode(boost::asio::io_context& ioContext, std::shared_ptr<Server> server, const X509RootCertificates& rootCas, const Configuration& config) {
  auto port = config.get<uint16_t>("ListenPort");
  auto identity = X509IdentityFiles::FromConfig(config.get_child("TlsIdentity"), rootCas);
  auto binaryParameters = pep::messaging::BinaryProtocol::CreateServerParameters(ioContext, port, std::move(identity));
  return messaging::Node::Create(*binaryParameters, *server);
}

// Helper class that (1) keeps a connection (and itself) alive until the connection is closed and (2) forwards the connection's uncaught read exceptions to a Server
class ConnectionKeeper {
private:
  std::shared_ptr<messaging::Connection> connection_;
  EventSubscription statusChange_;
  EventSubscription uncaughtReadException_;

  ConnectionKeeper(std::shared_ptr<messaging::Connection> connection, std::shared_ptr<Server> server)
    : connection_(std::move(connection)) {
    uncaughtReadException_ = connection_->onUncaughtReadException.subscribe([server](std::exception_ptr exception) {
      server->registerUncaughtReadException(exception);
      });
  }

public:
  static std::shared_ptr<ConnectionKeeper> Create(std::shared_ptr<messaging::Connection> connection, std::shared_ptr<Server> server) {
    std::shared_ptr<ConnectionKeeper> result(new ConnectionKeeper(connection, server));

    // Let the ConnectionKeeper keep itself alive until the connection gets closed
    result->statusChange_ = result->connection_->onStatusChange.subscribe([result /* keep the ConnectionKeeper instance alive */](const LifeCycler::StatusChange& change) {
      if (change.updated >= LifeCycler::Status::Finalizing) {
        // Discard this lambda, getting rid of the shared_ptr to the ConnectionKeeper, allowing the instance and its connection_ to be destroyed.
        result->statusChange_.cancel();
      }
      });

    return result;
  }
};

}

NetworkedServer::NetworkedServer(std::shared_ptr<boost::asio::io_context> ioContext, std::shared_ptr<Server> server, const X509RootCertificates& rootCas, const Configuration& config)
  : ioContext_(ioContext), server_(std::move(server)), network_(CreateNetworkingNode(*ioContext, server_, rootCas, config)) {
}

void NetworkedServer::start() {
  network_->start()
    .subscribe(
      [this](const messaging::Connection::Attempt::Result& result) {
        if (!result) {
          PEP_LOG(LogTag, Severity::Warning) << "Incoming connection to " << server_->describe() << " could not be established: " << GetExceptionMessage(result.exception());
        } else {
          ConnectionKeeper::Create(*result, server_);
        }
      },
      [](std::exception_ptr error) {
        PEP_LOG(LogTag, Severity::Error) << "Server networking failed due to " << GetExceptionMessage(error);
      },
      [this]() {
        // Happens when this NetworkedServer is destroyed
        PEP_LOG(LogTag, Severity::Info) << server_->describe() << " no longer accepts network connections";
      });

  ioContext_->run();
}

void NetworkedServer::stop() {
  ioContext_->stop();
}

}
