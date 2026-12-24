#pragma once
#include <QString>
#include <QJsonObject>
#include <QUuid>
#if defined(DM_HAVE_LIBSECRET)
#pragma push_macro("signals")
#undef signals
#include <libsecret/secret.h>
#pragma pop_macro("signals")
#endif

namespace speech::fish_keyring {
// The stable profile UUID is the only attribute. Voice IDs, connection names
// and credentials from other providers must never be used to look up a key.
inline bool applies(const QJsonObject &p) {
  return p["transport"]=="cloud" && p["engine"]=="fish";
}
#ifdef DM_HAVE_LIBSECRET
inline constexpr bool supported=true;
inline const SecretSchema schema={
    "org.dmspeaks.Studio.Fish",SECRET_SCHEMA_NONE,
    {{"connection",SECRET_SCHEMA_ATTRIBUTE_STRING},{nullptr,SECRET_SCHEMA_ATTRIBUTE_STRING}}};
#else
inline constexpr bool supported=false;
#endif

inline QString read(const QString &id, bool *ok=nullptr) {
  if(ok)*ok=false;
#ifdef DM_HAVE_LIBSECRET
  if(QUuid(id).isNull())return {};
  GError *error=nullptr;
  auto raw=secret_password_lookup_sync(&schema,nullptr,&error,"connection",id.toUtf8().constData(),nullptr);
  QString result;
  if(!error && raw)result=QString::fromUtf8(raw);
  if(raw)secret_password_free(raw);
  if(ok)*ok=!error;
  g_clear_error(&error);
  return result;
#else
  Q_UNUSED(id);
  return {};
#endif
}

inline bool write(const QString &id,const QString &value) {
#ifdef DM_HAVE_LIBSECRET
  if(QUuid(id).isNull() || value.contains(QChar::Null))return false;
  GError *error=nullptr;
  const auto attr=id.toUtf8();
  if(value.isEmpty()){
    secret_password_clear_sync(&schema,nullptr,&error,"connection",attr.constData(),nullptr);
  }else{
    auto bytes=value.toUtf8();
    const bool stored=secret_password_store_sync(&schema,"/org/freedesktop/secrets/collection/login",
      "DMSpeaks Studio · Fish Audio",bytes.constData(),nullptr,&error,"connection",attr.constData(),nullptr);
    bytes.fill(0);
    if(!stored){g_clear_error(&error);return false;}
  }
  if(error){g_clear_error(&error);return false;}
  bool ok=false;
  return read(id,&ok)==value && ok;
#else
  Q_UNUSED(id);
  Q_UNUSED(value);
  return false;
#endif
}
} // namespace speech::fish_keyring
