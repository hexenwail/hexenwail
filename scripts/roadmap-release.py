"""Preview completed roadmap work in BASE..HEAD with gh (read-only).

Example: python3 scripts/roadmap-release.py 0.8.1.9 HEAD
"""
import argparse
import re
import subprocess
import unicodedata

from roadmap import PROJECT, REPO, pages


# Use the actual closing event, not a mention, a linked open PR, or the
# issue's last edit date. Only the latest closure survives a reopen.
MERGE = 'merged mergeCommit{oid} repository{nameWithOwner}'
ITEM = '''status:fieldValueByName(name:"Status"){
    ...on ProjectV2ItemFieldSingleSelectValue{name}}
    content{
      ...on PullRequest{number title %s}
      ...on Issue{number title repository{nameWithOwner} closed stateReason
        timelineItems(last:1,itemTypes:[CLOSED_EVENT]){nodes{
          ...on ClosedEvent{closer{
            ...on Commit{oid repository{nameWithOwner}}
            ...on PullRequest{%s}
          }}
        }}
      }
    }''' % (MERGE, MERGE)


def landed_commit(content):
    if content['repository']['nameWithOwner'] != REPO:
        return None
    if 'stateReason' in content:
        if not content['closed'] or content['stateReason'] != 'COMPLETED':
            return None
        events = content['timelineItems']['nodes']
        content = events[0]['closer'] if events else None
        if not content or content['repository']['nameWithOwner'] != REPO:
            return None
        if 'oid' in content:
            return content['oid']
    if content['merged'] and content['mergeCommit']:
        return content['mergeCommit']['oid']
    return None


def plain_title(title):
    # Keep the entire title inside our own link text. No injected Markdown,
    # HTML, mentions, line breaks or invisible direction overrides.
    text = ' '.join(title.split())
    text = ''.join(c for c in text if not unicodedata.category(c).startswith('C'))
    return re.sub(r'[\\`*_{}\[\]()<>!~|&@#$]', lambda m: f'&#{ord(m[0])};', text)


def notes(items, commits):
    entries = {}
    for item in items:
        content = item['content']
        if not content or (item['status'] or {}).get('name') != 'Completed':
            continue
        if landed_commit(content) not in commits:
            continue
        number = content['number']
        path = 'pull' if 'merged' in content else 'issues'
        url = f'https://github.com/{REPO}/{path}/{number}'
        entries[number] = f"- [{plain_title(content['title'])} (#{number})]({url})"
    return '\n'.join(entries[n] for n in sorted(entries))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', help='previous release tag (exclusive)')
    parser.add_argument('head', nargs='?', default='HEAD', help='release commit (inclusive)')
    args = parser.parse_args()
    commits = subprocess.check_output(['git', 'rev-list', '--end-of-options',
                                       f'{args.base}..{args.head}', '--'], text=True)
    if commits:
        # The board archives completed cards after 30 days, even if a release
        # spans a longer interval. Git history, not archive status, sets the range.
        items = pages(PROJECT, 'items', ITEM, 'archivedStates:[ARCHIVED,NOT_ARCHIVED],')
        body = notes(items, set(commits.splitlines()))
        if body:
            print(body)


if __name__ == '__main__':
    main()
