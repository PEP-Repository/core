#pragma once

#include <pep/crypto/X509Certificate.hpp>
#include <pep/crypto/X509IdentityFiles.hpp>
#include <pep/networking/EndPoint.hpp>
#include <pep/networking/Protocol.hpp>
#include <pep/networking/TcpBasedProtocol.hpp>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/core/noncopyable.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace pep::networking {

/// TLS-enabled TCP networking.
class Tls : public TcpBasedProtocolImplementor<Tls> {
private:
  class NodeParameters;

public:
  /// \copydoc TcpBasedProtocolImplementor<Tls>::ClientParameters
  class ClientParameters;
  /// \copydoc TcpBasedProtocolImplementor<Tls>::ServerParameters
  class ServerParameters;
  
  /// Protocol specific state needed by a TLS node: (abstract) common ancestor for Tls::ClientComponent and Tls::ServerComponent
  class NodeComponent;

  /// Protocol specific state needed by a TLS client
  class ClientComponent;
  /// Protocol specific state needed by a TLS server
  class ServerComponent;

  /// \copydoc Protocol::name
  std::string name() const override { return "tls"; }

protected:
  std::shared_ptr<TcpBasedProtocol::Socket> createSocket(TcpBasedProtocol::ClientComponent& component) const override;
  std::shared_ptr<TcpBasedProtocol::Socket> createSocket(TcpBasedProtocol::ServerComponent& component) const override;
  std::shared_ptr<Protocol::ClientParameters> createClientParameters(const Protocol::ServerComponent& server) const override;
};


/// Protocol specific state needed by a TLS node: (abstract) common ancestor for Tls::ClientComponent and Tls::ServerComponent
class Tls::NodeComponent : boost::noncopyable {
  friend class Tls;

private:
  boost::asio::ssl::context sslContext_;

protected:
  NodeComponent();

  boost::asio::ssl::context& sslContext() noexcept { return sslContext_; }
  const boost::asio::ssl::context& sslContext() const noexcept { return sslContext_; }
};


/// \copydoc TcpBasedProtocolImplementor<Tls>::ClientParameters
class Tls::ClientParameters : public TcpBasedProtocolImplementor<Tls>::ClientParameters {
private:
  std::optional<std::filesystem::path> caCertFilePath_;
  bool skipPeerVerification_ = false;

public:
  /// \brief Constructor.
  /// \param ioContext The I/O context associated with the client.
  /// \param endPoint The endpoint to which the client will connect.
  ClientParameters(boost::asio::io_context& ioContext, EndPoint endPoint);

  /// \brief Gets the path to the file containing the (PEM-encoded) CA certificate (if available).
  /// \return (A reference to) this instance's path to the (PEM-encoded) CA certificate, or std::nullopt if no certificate file has been configured.
  const std::optional<std::filesystem::path>& caCertFilePath() const noexcept { return caCertFilePath_; }

  /// \brief Sets the path to the file containing the (PEM-encoded) CA certificate (if available).
  /// \param assign The path to the (PEM-encoded) CA certificate, or std::nullopt to configure the parameters without a CA certificate file path.
  /// \return (A reference to) this instance's path to the (PEM-encoded) CA certificate, or std::nullopt if no certificate file has been configured.
  const std::optional<std::filesystem::path>& caCertFilePath(const std::optional<std::filesystem::path>& assign) { return caCertFilePath_ = assign; }

  /// \brief Gets whether the client will skip verification of its peer's certificate.
  /// \return TRUE if the client will skip peer certificate verification; FALSE if it will perform said verification.
  bool skipPeerVerification() const noexcept { return skipPeerVerification_; }

  /// \brief Sets whether the client will skip verification of its peer's certificate.
  /// \param assign TRUE to have the client skip peer certificate verification; FALSE to have it perform said verification.
  /// \return TRUE if the client will skip peer certificate verification; FALSE if it will perform said verification.
  bool skipPeerVerification(bool assign) noexcept { return skipPeerVerification_ = assign; }
};


/// \copydoc TcpBasedProtocolImplementor<Tls>::ServerParameters
class Tls::ServerParameters : public TcpBasedProtocolImplementor<Tls>::ServerParameters {
private:
  X509IdentityFiles identity_;
  bool skipCertificateSecurityLevelCheck_ = false;

public:
  /// \brief Constructor.
  /// \param ioContext The I/O context associated with the server.
  /// \param port The port on which the server will be exposed. May be a sentinel value such as TcpBasedProtocol::ServerParameters::RandomPort.
  /// \param identity Configuration specifying the server's TLS identity.
  ServerParameters(boost::asio::io_context& ioContext, uint16_t port, X509IdentityFiles identity);

  /// \brief Gets the configuration containing the server's TLS identity.
  /// \return (A reference to) this instance's TLS identity configuration.
  const X509IdentityFiles& identity() const noexcept { return identity_; }

  /// \brief Gets whether the server will skip the security check of its certificate.
  /// \return TRUE if the server will skip its certificate security level check; FALSE if it will perform said check.
  bool skipCertificateSecurityLevelCheck() const noexcept { return skipCertificateSecurityLevelCheck_; }

  /// \brief Sets whether the server will skip the security check of its certificate.
  /// \param assign TRUE to have the server skip its certificate security level check; FALSE to have it perform said check.
  /// \return TRUE if the server will skip its certificate security level check; FALSE if it will perform said check.
  bool skipCertificateSecurityLevelCheck(bool assign) noexcept { return skipCertificateSecurityLevelCheck_ = assign; }
};


/// Protocol specific state needed by a TLS client
class Tls::ClientComponent : public TcpBasedProtocolImplementor<Tls>::ClientComponent, public NodeComponent {
public:
  /// \brief Constructor.
  /// \param parameters Parameters for this client component.
  explicit ClientComponent(const ClientParameters& parameters);
};


/// Protocol specific state needed by a TLS server
class Tls::ServerComponent : public TcpBasedProtocolImplementor<Tls>::ServerComponent, public NodeComponent {
public:
  /// \brief Constructor.
  /// \param parameters Parameters for this server component.
  explicit ServerComponent(const ServerParameters& parameters);
};

}
