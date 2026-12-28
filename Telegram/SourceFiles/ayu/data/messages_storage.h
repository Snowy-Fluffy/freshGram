// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/data/entities.h"

class DocumentData;
class History;
struct HistoryMessageEdition;

namespace AyuMessages {

constexpr auto kServiceDocumentType = 2;

void addEditedMessage(not_null<HistoryItem *> item);
// Tells by the settings and by what has changed whether to keep the old version.
[[nodiscard]] bool shouldSaveEdit(
	not_null<HistoryItem*> item,
	const HistoryMessageEdition &edit);
bool isBotMessage(not_null<const HistoryItem*> item);
ID storageUserId(not_null<PeerData*> peer);
std::vector<AyuMessageBase> loadEditedMessages(ID userId, ID dialogId, ID messageId, ID minId, ID maxId, int totalLimit);
bool hasRevisions(not_null<const HistoryItem*> item);

void addDeletedMessage(not_null<HistoryItem*> item);
void cacheDeletedMedia(not_null<HistoryItem*> item);
void restoreSavedMedia(not_null<HistoryItem*> item, const AyuMessageBase &message);
std::vector<ID> loadDeletedDialogIds(ID userId);
void saveTtlMedia(not_null<HistoryItem*> item);
std::optional<MTPMessageMedia> savedTtlMedia(not_null<History*> history, MsgId id);
void restoreTtlBytes(not_null<HistoryItem*> item);
MTPMessageMedia restoredMedia(const AyuMessageBase &message);
std::vector<AyuMessageBase> searchDeletedMessages(ID userId, ID dialogId, ID topicId, ID fromId, const std::string &query, int limit, bool withMedia = false);
std::vector<DeletedExtra> loadDeletedExtras(ID userId, ID dialogId);
std::vector<DeletedMarkup> loadDeletedMarkups(ID userId, ID dialogId);
std::vector<DeletedRank> loadDeletedRanks(ID userId, ID dialogId);
void restoreExtra(not_null<HistoryItem*> item, const DeletedExtra &extra);
std::vector<AyuMessageBase> loadDeletedMessages(ID userId, ID dialogId, ID topicId, ID minId, ID maxId, int totalLimit, const std::string &searchQuery);
bool hasDeletedMessages(not_null<PeerData*> peer, ID topicId);
void flushPending();
void removeDeletedMessage(not_null<HistoryItem*> item);
void clearDeletedMessages(not_null<PeerData*> peer, ID topicId);
void clearAllDeleted();
void clearDeletedDatabase();
void clearSavedMedia();
void hideSavedMediaNames();
void clearUserDatabase(ID userId);
void clearUserMedia(ID userId);
void clearOpenedMedia();
// Drops the decrypted copies without waiting, the files are wiped on a thread.
void releaseOpenedMedia();
[[nodiscard]] QString openedMediaDirectory();
bool prepareLargeMedia(not_null<DocumentData*> document);

struct SavedFileKey {
	ID userId = 0;
	ID dialogId = 0;
	ID messageId = 0;
};
// Thread safe, overwrites and removes the media saved for the messages.
void removeSavedFiles(const std::vector<SavedFileKey> &keys);
void clearEverything();

}
