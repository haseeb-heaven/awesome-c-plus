"""Small helpers used by the C+ code editor samples."""


class Buffer:
    def __init__(self, text=""):
        self.lines = text.splitlines()

    def find(self, needle):
        hits = []
        for i, line in enumerate(self.lines):
            if needle in line:
                hits.append((i + 1, line.index(needle)))
        return hits


def word_count(text):
    # count the words in a text
    return len(text.split())


if __name__ == "__main__":
    buf = Buffer("alpha beta\nbeta gamma\n")
    print(buf.find("beta"))
