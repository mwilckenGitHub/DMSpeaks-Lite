#include "studio_balance.h"
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>

namespace speech {
QJsonObject parseBalance(int status, const QByteArray &body) {
  if (status < 100)
    return {{"error", "Fish balance unavailable. Try Refresh."}};
  if (status == 403 && body.left(4096).contains("billing:read"))
    return {{"error", "Billing / Wallet Read required (HTTP 403)."}, {"manual", true}};
  if (status == 401)
    return {{"error", "Fish API key expired or invalid (HTTP 401)."}, {"manual", true}};
  if (status != 200)
    return {{"error", QString("Fish balance unavailable (HTTP %1).").arg(status)},
            {"manual", status == 403 || status == 404 || status == 429}};

  QJsonParseError error;
  const auto json = QJsonDocument::fromJson(body, &error).object();
  if (error.error != QJsonParseError::NoError)
    return {{"error", "Fish balance unavailable. Try Refresh."}};
  const auto amount = json.value("available_credit").toString();
  // Preserve the exact decimal receipt, including fractions too small for double.
  static const QRegularExpression pattern(R"(\A(-?)([0-9]{1,15})(?:\.([0-9]{1,32}))?\z)");
  const auto match = pattern.match(amount);
  if (!match.hasMatch())
    return {{"error", "Fish did not report a valid available balance."}};
  QString whole = QString::number(match.captured(2).toLongLong());
  const QString fraction = match.captured(3);
  const bool zero = whole == "0" && fraction.count('0') == fraction.size();
  const bool negative = !zero && amount.startsWith('-');
  const QString cents = (fraction + "00").left(2);
  auto state = json.value("balance_status").toString();
  if (state != "normal" && state != "low" && state != "empty" && state != "zero")
    state = "unknown";
  for (auto i = whole.size() - 3; i > 0; i -= 3) whole.insert(i, ',');
  QString shown = (negative ? "-$" : "$") + whole + "." + cents;
  if (!zero && whole == "0" && cents == "00")
    shown = negative ? "below $0.00" : "< $0.01";
  shown += " available";
  if (zero || negative || state == "empty" || state == "zero") shown += " · Empty";
  else if (state == "low") shown += " · Low";
  return {{"available_usd", amount}, {"balance_status", state}, {"message", shown}};
}

void requestBalance(QObject *owner, const QString &key, BalanceResult complete) {
  if (key.isEmpty() || key.contains('\r') || key.contains('\n')) {
    QTimer::singleShot(0, owner, [complete] {
      complete({{"error", "No Fish API key for this connection."}, {"manual", true}});
    });
    return;
  }
  // A short-lived manager keeps this credential out of other providers' requests.
  auto *manager = new QNetworkAccessManager(owner);
  QNetworkRequest request(QUrl("https://api.fish.audio/wallet/self/api-credit"));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  request.setRawHeader("Authorization", "Bearer " + key.toUtf8());
  auto *reply = manager->get(request);
  constexpr qint64 limit = 65536;
  reply->setReadBufferSize(limit + 1);
  QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
    if (reply->bytesAvailable() > limit) reply->abort();
  });
  QTimer::singleShot(7000, reply, [reply] { if (reply->isRunning()) reply->abort(); });
  QObject::connect(reply, &QNetworkReply::finished, owner, [manager, reply, complete] {
    manager->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!reply->isReadable() || reply->bytesAvailable() > limit ||
        (status == 200 && reply->error() != QNetworkReply::NoError)) {
      complete(parseBalance(0, {}));
      return;
    }
    complete(parseBalance(status, reply->read(limit)));
  });
}
}
